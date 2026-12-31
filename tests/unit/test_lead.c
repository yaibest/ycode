/* The list of work (core/lead/, docs/design/lead/worklist.md): whose words an item has, whom each one waits for, what becomes
 * of it, what set_work is asked, what agents are told; and a made-up world in which sessions end, fail and are stopped, the
 * person clicks and the app goes, at random, where every item always says truly whom it waits for. */
#include "unit.h"
#include "core/lead/lead.h"
#include "core/core_internal.h"   /* yc_item, yc_work_ran */
#include <stdlib.h>
#include <string.h>

/* ---- a list by hand ---- */

static yc_lead *list_new(int mode, int64_t keeper) {
    yc_lead *l = yb_calloc(1, sizeof *l);
    l->id = l->project = 1;
    l->mode = mode;
    l->thread = keeper;
    l->together = 1;
    return l;
}

static yc_work *put(yc_lead *l, int64_t id, int state, const char *title) {
    yc_work *w = yc_lead_add(l, id);
    if (!w) return NULL;
    w->project = 1;
    w->state = state;
    w->title = yb_strdup(title);
    w->done = yb_strdup("it works");
    return w;
}

static bool waits(const yc_lead *l, const yc_work *w, int whom, int why, int64_t item) {
    const yc_wait q = yc_work_waits(l, w);
    if (q.whom == whom && q.why == why && q.item == item) return true;
    printf("  #%lld waits for %d, why %d, #%lld\n", (long long)w->id, q.whom, q.why, (long long)q.item);
    return false;
}

/* ---- whose words ---- */

static bool in(const char *words, const char *message) {
    size_t n;
    char *f = yc_said_fold(words, strlen(words), &n, NULL);
    const bool yes = yc_said_in(f, n, message, strlen(message));
    free(f);
    return yes;
}

static void words(void) {
    CHECK(in("加个标签筛选", "列表页，加个标签筛选。再把导出也带上。"));
    CHECK(in("加 个标签，筛选！", "列表页，加个标签筛选。"));              /* spaces and marks are of no account */
    CHECK(in("Add a Filter, please", "could you ADD a filter -- please?"));
    CHECK(in("ＡＰＩ的分页", "API 的分页要改"));                         /* full width */
    CHECK(in("ÉTÉ", "l'été"));
    CHECK(!in("加个标签过滤", "加个标签筛选"));                           /* another word: not theirs */
    CHECK(!in("。，！", "。，！") && !in("", "anything"));                /* nothing left to compare */
    int chars;
    size_t n;
    char *f = yc_said_fold("可以，就 按 A 做！\xf0\x9f\x91\x8d", strlen("可以，就 按 A 做！\xf0\x9f\x91\x8d"), &n, &chars);
    CHECK(chars == 6 && !strcmp(f, "可以就按a做"));
    free(f);
    const char broken[] = "a\xe5\x8a" "b\xff\0c\xf0\x9f";                 /* cut characters, a NUL: left out, never read past */
    f = yc_said_fold(broken, sizeof broken - 1, &n, &chars);
    CHECK(chars == 3 && n == 3 && !memcmp(f, "abc", 3));
    free(f);
    f = yc_said_fold("a\xed\xa0\x80\xc1\x81" "b", 7, &n, &chars);         /* half of a pair, an A written too long */
    CHECK(n == 2 && !strcmp(f, "ab"));
    free(f);
}

/* ---- told to wait ---- */

/* what they said, the newest first: the words that have it wait (NULL none) */
static bool held(const char *want, const char *newest, const char *before) {
    const char *const said[] = { newest, before };
    char *s = yc_said_held(said, before ? 2 : 1);
    const bool ok = want ? s && !strcmp(s, want) : !s;
    if (!ok) printf("  held: %s, by \"%s\"\n", s ? s : "(no)", newest);
    free(s);
    return ok;
}

static void to_wait(void) {
    static const char *const waits_[] = {
        "先说说你打算怎么改，先别动手。", "先别改", "这个先不做，以后再说", "先别动……我再想想", "登录页要改一下（先别动），我先看看", "数据库那边等我确认了再动", "先放着", "只分析，不要改代码。",
        "Don't start yet", "Hold off for now, I'll be back", "Show me the plan first!", "wait until I say so", "Tell me first how you would do it", "Do not change anything: I only want to know", "hold on",
    }, *const does[] = {
        "先别改测试", "先改登录页", "把登录页改成新样子", "不要改代码风格", "请分析一下为什么慢", "The tests are not yet green, fix them", "wait until it is done, then run the tests", "Start with the login page", "", "。，！", "?",
    }, *const go[] = { "可以", "好的。", "行，就按这个来", "没问题，开始吧", "继续", "OK", "Go ahead.", "Looks good. Do it.", "yes", "用第二种。那就这么做" },
      *const no_go[] = { "那数据库怎么改？", "如果要改，要动哪些文件", "好，我看看", "不用继续", "可以改吗", "How would you do it?", "tell me how you would do it", "Two days ago only the first one was slow", "第二种的按钮用蓝色", "Can we go on?" };
    for (size_t i = 0; i < sizeof waits_ / sizeof *waits_; i++) CHECK(held(waits_[i], waits_[i], NULL));
    for (size_t i = 0; i < sizeof does / sizeof *does; i++) CHECK(held(NULL, does[i], NULL) && held("先别动", does[i], "先别动"));   /* (nothing of it: what they said before that counts) */
    for (size_t i = 0; i < sizeof go / sizeof *go; i++) CHECK(held(NULL, go[i], "先别动手") && held("先别改", "先别改", go[i]));
    for (size_t i = 0; i < sizeof no_go / sizeof *no_go; i++) CHECK(held("Don't start yet.", no_go[i], "Do the login page. Don't start yet. It is slow."));
    CHECK(held("先别动手。", "登录页太慢了！\n  先别动手。\n好了告诉我", NULL) && held("??先别改?", "\xff\xe5先别改\xe5", NULL) && held("先别 改", "先别\t改", NULL));
    /* a long sentence: from where it says so, a line, no more than there is room for */
    yb_buf b = { 0 };
    while (b.len < 2 * YC_SAID_HELD) yb_buf_puts(&b, "登录页太慢了，");
    yb_buf_puts(&b, "先别动手，\t等我看完");
    static const char tail[] = "登录页太慢了，先别动手， 等我看完";
    char *s = yb_buf_take(&b), *cut = yc_said_held((const char *const[]){ s }, 1);
    CHECK(cut && strlen(cut) <= YC_SAID_HELD && strlen(cut) > YC_SAID_HELD / 2 && !strncmp(cut, "登录页", 9) && !strcmp(cut + strlen(cut) - (sizeof tail - 1), tail));
    free(cut);
    free(s);
    while (b.len < 2 * YC_SAID_HELD) yb_buf_puts(&b, "登录页太慢了");
    yb_buf_puts(&b, "先别动手");
    s = yb_buf_take(&b);
    cut = yc_said_held((const char *const[]){ s }, 1);
    CHECK(cut && strlen(cut) <= YC_SAID_HELD && yb_utf8_valid(cut, strlen(cut)) && !strncmp(cut, "登录页", 9));   /* (no comma in it: its beginning) */
    free(cut);
    free(s);
    CHECK(!yc_said_held(NULL, 0));

    /* the agent says itself that it waits: at the beginning, however it is set */
    static const struct { const char *said, *what; } SAYS[] = {
        { "Waiting for the person: which of the two?", "which of the two?" }, { "**Waiting for the person:** your yes", "your yes" }, { "\n## waiting for the person:\n\nthe plan", "the plan" },
        { "Waiting for the person：等你点头", "等你点头" }, { "Waiting for the person:", "" }, { "It is done. Waiting for the person: x", NULL }, { "Waiting for the person", NULL }, { "Waiting for the persons: x", NULL }, { "", NULL }, { NULL, NULL },
        /* one that did it all fills it in like a form */
        { "Waiting for the person: no.\n\nI went ahead and made the change", NULL }, { "Waiting for the person: None", NULL }, { "Waiting for the person: nothing\n\nDone.", NULL }, { "Waiting for the person: no — it is done", NULL },
        { "Waiting for the person: n/a (nobody said so)", NULL }, { "Waiting for the person: 没有。都做完了", NULL }, { "**Waiting for the person: 无**", NULL }, { "Waiting for the person: nothing has changed yet. Which one?", "nothing has changed yet. Which one?" },
        { "Waiting for the person: 没有改文件，选哪个？", "没有改文件，选哪个？" }, { "Waiting for the person: no-op or an error?", "no-op or an error?" }, { "Waiting for the person: not decided: a or b", "not decided: a or b" } };
    for (size_t i = 0; i < sizeof SAYS / sizeof *SAYS; i++) {
        const char *w = yc_work_awaits(SAYS[i].said);
        CHECK(SAYS[i].what ? w && !strcmp(w, SAYS[i].what) : !w);
    }
}

/* ---- whom each waits for ---- */

static void waiting(void) {
    yc_lead *l = list_new(YC_LEAD_HAND, 7);
    yc_work *a = put(l, 1, YC_WORK_IDEA, "a"), *b = put(l, 2, YC_WORK_QUEUED, "b");
    CHECK(waits(l, a, YC_FOR_PERSON, YC_WAIT_YES, 0) && waits(l, b, YC_FOR_PERSON, YC_WAIT_START, 0) && !yc_lead_next(l));
    b->flags = YC_WORKF_GO;
    CHECK(waits(l, b, YC_FOR_APP, YC_WAIT_NOW, 0) && yc_lead_next(l) == b);
    /* the reasons one after the other: the one above hides those below */
    yc_work *c = put(l, 3, YC_WORK_DOING, "c");
    c->thread = 30;
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_ROOM, 0) && !yc_lead_next(l) && yc_lead_running(l) == 1);
    l->together = 2;
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_CLASH, 3));
    b->touches = yb_strdup("web/src\ndocs/a.md");
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_CLASH, 3));                     /* the other does not say what it touches */
    c->touches = yb_strdup("api\nweb/srcs");
    CHECK(waits(l, b, YC_FOR_APP, YC_WAIT_NOW, 0));                        /* web/srcs is not in web/src */
    yb_replace(&c->touches, "web/src/list.ts");
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_CLASH, 3));
    yb_replace(&c->touches, "web/");
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_CLASH, 3));
    c->project = 2;
    CHECK(waits(l, b, YC_FOR_APP, YC_WAIT_NOW, 0));                        /* another repository */
    c->project = 1;
    yb_replace(&c->touches, "api");
    c->plain = true;
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_CLASH, 3));                     /* no worktree of its own: one at a time */
    c->plain = false;
    l->crowded = true;
    CHECK(waits(l, b, YC_FOR_APP, YC_WAIT_CROWD, 0) && !yc_lead_next(l) && !yc_work_asks(l, b) && !yc_lead_rests(l));   /* the list has a place, the agents of all projects have none */
    l->crowded = false;
    yc_work *back[YC_WORK_PILE];
    for (int i = 0; i < YC_WORK_PILE; i++) back[i] = put(l, 10 + i, YC_WORK_BACK, "back");
    CHECK(waits(l, b, YC_FOR_LEAD, YC_WAIT_PILE, 0) && waits(l, back[0], YC_FOR_LEAD, YC_WAIT_JUDGE, 0));
    b->flags = 0;
    CHECK(waits(l, b, YC_FOR_PERSON, YC_WAIT_START, 0));
    l->mode = YC_LEAD_AUTO;
    CHECK(waits(l, b, YC_FOR_LEAD, YC_WAIT_PILE, 0));
    b->command = yb_strdup("make setup");
    CHECK(waits(l, b, YC_FOR_PERSON, YC_WAIT_COMMAND, 0));
    b->after[b->nafter++] = 3;
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_AFTER, 3));
    b->gone = 9;
    CHECK(waits(l, b, YC_FOR_LEAD, YC_WAIT_GONE, 9));
    b->flags = YC_WORKF_LATER;
    CHECK(waits(l, b, YC_FOR_PERSON, YC_WAIT_LATER, 0));
    /* one that was started */
    CHECK(waits(l, c, YC_FOR_WORKER, YC_WAIT_WORK, 0));
    c->until = 5;
    c->net = true;
    CHECK(waits(l, c, YC_FOR_APP, YC_WAIT_NET, 0) && yc_lead_running(l) == 1);
    c->net = false;
    CHECK(waits(l, c, YC_FOR_APP, YC_WAIT_LIMIT, 0) && yc_lead_running(l) == 1);   /* (it goes on by itself: its place is kept) */
    c->making = true;
    CHECK(waits(l, c, YC_FOR_APP, YC_WAIT_TREE, 0));
    c->making = false;
    c->flags = YC_WORKF_HALT;
    CHECK(waits(l, c, YC_FOR_PERSON, YC_WAIT_STOPPED, 0) && !yc_lead_running(l));
    c->permit = true;
    CHECK(waits(l, c, YC_FOR_PERSON, YC_WAIT_PERMIT, 0));
    c->flags |= YC_WORKF_TAKEN;
    CHECK(waits(l, c, YC_FOR_PERSON, YC_WAIT_TAKEN, 0));
    /* finished, held up; and with nobody to keep the list, all of the keeper's is the person's */
    yc_work *d = put(l, 20, YC_WORK_DONE, "d"), *e = put(l, 21, YC_WORK_STUCK, "e");
    CHECK(waits(l, d, YC_FOR_PERSON, YC_WAIT_MERGE, 0) && waits(l, e, YC_FOR_LEAD, YC_WAIT_STUCK, 0));
    d->flags = YC_WORKF_LOOK;
    CHECK(waits(l, d, YC_FOR_PERSON, YC_WAIT_LOOK, 0));
    d->flags |= YC_WORKF_SEEN;
    CHECK(waits(l, d, YC_FOR_PERSON, YC_WAIT_MERGE, 0));
    CHECK(!yc_lead_for_person(l) && yc_work_asks(l, c));                  /* not the idea, not the one to merge; nor the one taken over: they know of it */
    l->thread = 0;
    CHECK(waits(l, e, YC_FOR_PERSON, YC_WAIT_STUCK, 0) && waits(l, back[0], YC_FOR_PERSON, YC_WAIT_JUDGE, 0));
    CHECK(yc_lead_for_person(l) == 1 + YC_WORK_PILE);
    d->state = YC_WORK_MERGED;
    CHECK(waits(l, d, YC_FOR_NOBODY, YC_WAIT_NOTHING, 0));
    yc_lead_free(l);
    /* several in their turn: as many as there is room for begin now, no more say so; one that changes the same as one of those is after it */
    l = list_new(YC_LEAD_AUTO, 7);
    a = put(l, 1, YC_WORK_QUEUED, "a"); b = put(l, 2, YC_WORK_QUEUED, "b"); c = put(l, 3, YC_WORK_QUEUED, "c"); d = put(l, 4, YC_WORK_QUEUED, "d");
    CHECK(waits(l, a, YC_FOR_APP, YC_WAIT_NOW, 0) && waits(l, b, YC_FOR_ITEM, YC_WAIT_ROOM, 0) && waits(l, d, YC_FOR_ITEM, YC_WAIT_ROOM, 0) && yc_lead_next(l) == a);
    l->together = 2;
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_CLASH, 1) && waits(l, d, YC_FOR_ITEM, YC_WAIT_CLASH, 1));
    a->touches = yb_strdup("api"); b->touches = yb_strdup("api/x"); c->touches = yb_strdup("web"); d->touches = yb_strdup("docs");
    CHECK(waits(l, a, YC_FOR_APP, YC_WAIT_NOW, 0) && waits(l, b, YC_FOR_ITEM, YC_WAIT_CLASH, 1) && waits(l, c, YC_FOR_APP, YC_WAIT_NOW, 0) && waits(l, d, YC_FOR_ITEM, YC_WAIT_ROOM, 0));
    a->flags = YC_WORKF_LATER;
    CHECK(waits(l, b, YC_FOR_APP, YC_WAIT_NOW, 0) && waits(l, c, YC_FOR_APP, YC_WAIT_NOW, 0) && waits(l, d, YC_FOR_ITEM, YC_WAIT_ROOM, 0) && yc_lead_next(l) == b);
    a->flags = 0;
    a->state = YC_WORK_DOING;
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_CLASH, 1) && yc_lead_next(l) == c && waits(l, d, YC_FOR_ITEM, YC_WAIT_ROOM, 0));
    b->state = c->state = YC_WORK_DOING;                                       /* (more than there is room for) */
    CHECK(waits(l, d, YC_FOR_ITEM, YC_WAIT_ROOM, 0) && !yc_lead_next(l));
    /* begun, and its conversation waits for a place among all the agents: said, and it keeps its place in the list */
    c->crowd = true;
    CHECK(waits(l, c, YC_FOR_APP, YC_WAIT_CROWD, 0) && yc_lead_running(l) == 3 && !yc_work_asks(l, c));
    yc_lead_free(l);
    /* as many as the person says, up to YC_LEAD_TOGETHER; what waits to be judged stops it once it is as many */
    l = list_new(YC_LEAD_AUTO, 7);
    for (int i = 0; i < YC_LEAD_TOGETHER + 2; i++) {
        yc_work *w = put(l, i + 1, YC_WORK_QUEUED, "one of many");
        char path[16];
        snprintf(path, sizeof path, "d%d", i);
        w->touches = yb_strdup(path);
    }
    for (int most = 1; most <= YC_LEAD_TOGETHER + 1; most += most < 8 ? 1 : 8) {
        l->together = most;
        int now = 0;
        for (int i = 0; i < l->nworks; i++) now += yc_work_waits(l, l->works[i]).why == YC_WAIT_NOW;
        CHECK(now == (most > YC_LEAD_TOGETHER ? YC_LEAD_TOGETHER : most) && yc_lead_together(l) == now);
    }
    l->together = 8;
    for (int i = 0; i < 7; i++) l->works[i]->state = YC_WORK_BACK;
    CHECK(waits(l, l->works[7], YC_FOR_APP, YC_WAIT_NOW, 0));
    l->works[7]->state = YC_WORK_BACK;
    CHECK(waits(l, l->works[8], YC_FOR_LEAD, YC_WAIT_PILE, 0));
    yc_lead_free(l);
}

/* ---- what becomes of one ---- */

static void steps(void) {
    yc_lead *l = list_new(YC_LEAD_HAND, 7);
    yc_work *a = put(l, 1, YC_WORK_IDEA, "first"), *b = put(l, 2, YC_WORK_QUEUED, "second"), *c = put(l, 3, YC_WORK_QUEUED, "third");
    b->after[b->nafter++] = 1;
    c->after[c->nafter++] = 1;
    CHECK(!yc_work_on(l, a, YC_WE_OPEN) && !yc_work_on(l, a, YC_WE_END) && !yc_work_on(l, a, YC_WE_LATER));
    CHECK(yc_work_on(l, a, YC_WE_GO) && a->state == YC_WORK_QUEUED && a->source == YC_WORK_AGREED);
    CHECK(yc_work_on(l, a, YC_WE_LATER) && !yc_lead_next(l) && yc_work_on(l, a, YC_WE_READY) && !yc_lead_next(l));   /* (put off: it is to be started anew) */
    CHECK(yc_work_on(l, a, YC_WE_GO) && yc_lead_next(l) == a && yc_work_on(l, a, YC_WE_OPEN) && a->making);
    CHECK(!yc_work_on(l, a, YC_WE_HELD) && !yc_work_on(l, a, YC_WE_OPENED) && !yc_work_on(l, a, YC_WE_HALT));       /* no command, no conversation yet */
    a->command = yb_strdup("make setup");
    CHECK(yc_work_on(l, a, YC_WE_HELD) && a->state == YC_WORK_QUEUED && waits(l, a, YC_FOR_PERSON, YC_WAIT_COMMAND, 0));
    yb_replace(&a->command, NULL);
    CHECK(yc_lead_next(l) == a && yc_work_on(l, a, YC_WE_OPEN));                                                    /* agreed: by itself */
    a->thread = 50;
    CHECK(!yc_work_on(l, a, YC_WE_TURN) && yc_work_on(l, a, YC_WE_OPENED) && !(a->flags & YC_WORKF_GO) && yc_work_on(l, a, YC_WE_TURN));
    CHECK(yc_work_on(l, a, YC_WE_HALT) && !yc_work_on(l, a, YC_WE_END) && !yc_work_on(l, a, YC_WE_FAIL) && yc_work_on(l, a, YC_WE_TURN) && !(a->flags & YC_WORKF_HALT));
    CHECK(yc_work_on(l, a, YC_WE_END) && a->state == YC_WORK_BACK);
    CHECK(yc_work_on(l, a, YC_WE_RETURN) && a->backs == 1 && a->state == YC_WORK_DOING && yc_work_on(l, a, YC_WE_FAIL) && a->state == YC_WORK_STUCK && a->fails == 1);
    CHECK(yc_work_on(l, a, YC_WE_RETURN) && a->backs == 1 && yc_work_on(l, a, YC_WE_FAIL) && a->fails == 2);   /* (told how to go on: that is not to be wrong once more) */
    CHECK(yc_work_on(l, a, YC_WE_AGAIN) && !a->thread && a->was == 50 && yc_lead_next(l) == a && yc_work_on(l, a, YC_WE_OPEN));
    CHECK(yc_work_on(l, a, YC_WE_REDO) && a->state == YC_WORK_QUEUED && yc_work_on(l, a, YC_WE_OPEN));              /* the app went meanwhile */
    a->thread = 51;
    CHECK(yc_work_on(l, a, YC_WE_OPENED) && yc_work_on(l, a, YC_WE_TAKE) && !yc_work_on(l, a, YC_WE_END) && yc_work_on(l, a, YC_WE_GIVE_BUSY) && a->state == YC_WORK_DOING);
    CHECK(yc_work_on(l, a, YC_WE_TAKE) && yc_work_on(l, a, YC_WE_GIVE) && a->state == YC_WORK_BACK);                /* given back with nobody at it: back */
    CHECK(yc_work_on(l, a, YC_WE_PASS) && a->state == YC_WORK_DONE && !a->fails && yc_work_on(l, a, YC_WE_LOOKED) && a->state == YC_WORK_DONE);
    CHECK(yc_work_on(l, a, YC_WE_TURN) && a->state == YC_WORK_DOING && !(a->flags & YC_WORKF_SEEN));                /* spoken to again: what passed is changed */
    CHECK(!yc_work_on(l, a, YC_WE_MERGED) && yc_work_on(l, a, YC_WE_END) && yc_work_on(l, a, YC_WE_LOST) && a->state == YC_WORK_BACK && !a->thread);
    CHECK(!yc_work_on(l, a, YC_WE_RETURN) && yc_work_on(l, a, YC_WE_PASS));
    b->changed = c->changed = false;
    CHECK(waits(l, b, YC_FOR_ITEM, YC_WAIT_AFTER, 1) && yc_work_on(l, a, YC_WE_MERGED) && !b->nafter && b->changed && !b->gone && !c->nafter);
    CHECK(!yc_work_on(l, a, YC_WE_DROP) && !yc_work_on(l, a, YC_WE_TURN));                                          /* it is over */
    yc_lead_sweep(l);
    CHECK(l->nworks == 2 && l->works[0] == b && !yc_lead_work(l, 1));
    /* dropped: the one that waits for it is asked about */
    c->after[c->nafter++] = 2;
    CHECK(yc_work_on(l, b, YC_WE_DROP) && !c->nafter && c->gone == 2 && c->gone_title && !strcmp(c->gone_title, "second") && waits(l, c, YC_FOR_LEAD, YC_WAIT_GONE, 2));
    yc_lead_sweep(l);
    /* nothing changed: passed is all there is to it, unless the person is to look */
    yc_work *d = put(l, 4, YC_WORK_BACK, "an answer"), *e = put(l, 5, YC_WORK_BACK, "a survey");
    d->flags = YC_WORKF_EMPTY;
    e->flags = YC_WORKF_EMPTY | YC_WORKF_LOOK;
    CHECK(yc_work_on(l, d, YC_WE_PASS) && d->state == YC_WORK_MERGED && yc_work_on(l, e, YC_WE_PASS) && e->state == YC_WORK_DONE && yc_work_on(l, e, YC_WE_LOOKED) && e->state == YC_WORK_MERGED);
    yc_lead_sweep(l);
    /* a conversation of the person's handed over goes on with it: how its turn ends is the item's end only once it knows that it does one */
    yc_work *h = yc_lead_hand(l, 6, 60, true);
    CHECK(h && h->state == YC_WORK_DOING && h->thread == 60 && !h->was && h->source == YC_WORK_HANDED && h->flags == YC_WORKF_TELL && !h->making && yc_lead_running(l) == 1);
    CHECK(!yc_work_on(l, h, YC_WE_END) && yc_work_on(l, h, YC_WE_TURN) && !yc_work_on(l, h, YC_WE_END) && yc_work_on(l, h, YC_WE_TAKE) && !yc_work_on(l, h, YC_WE_END) && yc_work_on(l, h, YC_WE_GIVE) && h->state == YC_WORK_DOING);
    CHECK(yc_work_on(l, h, YC_WE_TOLD) && !h->flags && !yc_work_on(l, h, YC_WE_TOLD) && yc_work_on(l, h, YC_WE_END) && h->state == YC_WORK_BACK);
    /* ... or another one takes over from it, started because the person said so; until that one is told, what there is of it is in the one before */
    yc_work *m = yc_lead_hand(l, 7, 61, false);
    CHECK(m && m->state == YC_WORK_QUEUED && m->was == 61 && !m->thread && m->source == YC_WORK_HANDED && yc_lead_next(l) == m && yc_work_on(l, m, YC_WE_OPEN) && !yc_work_on(l, m, YC_WE_TOLD));
    m->thread = 62;
    CHECK(yc_work_on(l, m, YC_WE_OPENED) && !yc_work_on(l, m, YC_WE_END) && yc_work_on(l, m, YC_WE_FAIL) && yc_work_on(l, m, YC_WE_AGAIN) && m->was == 61 && !m->thread && yc_work_on(l, m, YC_WE_OPEN));
    m->thread = 63;
    CHECK(yc_work_on(l, m, YC_WE_OPENED) && yc_work_on(l, m, YC_WE_TOLD) && yc_work_on(l, m, YC_WE_FAIL) && yc_work_on(l, m, YC_WE_AGAIN) && m->was == 63 && yc_work_on(l, m, YC_WE_DROP));
    /* deleted before it knew: whoever does it now begins from what is known of it */
    yc_work *g = yc_lead_hand(l, 8, 64, true);
    CHECK(yc_work_on(l, g, YC_WE_LOST) && g->state == YC_WORK_STUCK && g->was == 64 && !g->thread && yc_work_on(l, g, YC_WE_AGAIN) && g->was == 64 && (g->flags & YC_WORKF_TELL) && yc_work_on(l, g, YC_WE_DROP) && !(g->flags & YC_WORKF_TELL));
    CHECK(!yc_work_on(l, c, YC_WE_HANDED) && !yc_work_on(l, h, YC_WE_HANDED));
    yc_lead_sweep(l);
    /* its turn ended with files changed and nothing committed: told to commit, once; and as long as nothing is, it cannot pass */
    yc_work *u = put(l, 9, YC_WORK_DOING, "not committed");
    u->thread = 67;
    CHECK(yc_work_on(l, u, YC_WE_URGE) && u->state == YC_WORK_DOING && (u->flags & YC_WORKF_URGED) && !yc_work_on(l, u, YC_WE_URGE) && yc_work_on(l, u, YC_WE_TURN) && (u->flags & YC_WORKF_URGED));
    CHECK(yc_work_on(l, u, YC_WE_HALT) && !yc_work_on(l, u, YC_WE_URGE) && yc_work_on(l, u, YC_WE_TURN) && yc_work_on(l, u, YC_WE_END) && u->state == YC_WORK_BACK && !(u->flags & YC_WORKF_URGED) && !yc_work_on(l, u, YC_WE_URGE));
    u->flags |= YC_WORKF_LOOSE;   /* (push.c, which knows) */
    CHECK(!yc_work_on(l, u, YC_WE_PASS) && u->state == YC_WORK_BACK && yc_work_on(l, u, YC_WE_RETURN) && yc_work_on(l, u, YC_WE_TURN) && !yc_work_on(l, u, YC_WE_URGE));   /* (it was told: now it is the main conversation's) */
    CHECK(yc_work_on(l, u, YC_WE_END) && !(u->flags & YC_WORKF_LOOSE) && yc_work_on(l, u, YC_WE_RETURN) && yc_work_on(l, u, YC_WE_URGE) && yc_work_on(l, u, YC_WE_FAIL) && !(u->flags & YC_WORKF_URGED));
    u->flags |= YC_WORKF_LOOSE;
    CHECK(yc_work_on(l, u, YC_WE_AGAIN) && !(u->flags & YC_WORKF_LOOSE) && yc_work_on(l, u, YC_WE_OPEN));           /* another one: not told so yet */
    u->thread = 68;
    CHECK(!yc_work_on(l, u, YC_WE_URGE) && yc_work_on(l, u, YC_WE_OPENED) && yc_work_on(l, u, YC_WE_URGE) && yc_work_on(l, u, YC_WE_LOST) && u->state == YC_WORK_STUCK && !(u->flags & YC_WORKF_URGED));
    CHECK(yc_work_on(l, u, YC_WE_AGAIN) && yc_work_on(l, u, YC_WE_OPEN));
    u->thread = 69;
    CHECK(yc_work_on(l, u, YC_WE_OPENED) && yc_work_on(l, u, YC_WE_END));
    u->flags |= YC_WORKF_LOOSE;
    CHECK(yc_work_on(l, u, YC_WE_MERGED) && !(u->flags & YC_WORKF_LOOSE));                                          /* the person knows better */
    yc_lead_free(l);
    l = list_new(YC_LEAD_HAND, 7);
    while (l->nworks < YC_WORKS_MAX) put(l, 100 + l->nworks, YC_WORK_QUEUED, "one more");
    CHECK(!yc_lead_hand(l, 300, 65, true) && !yc_lead_hand(l, 301, 66, false) && l->nworks == YC_WORKS_MAX);
    yc_lead_free(l);
}

/* ---- what set_work is asked ---- */

typedef struct { const char *message; } person;   /* what the person wrote, of these tests */

static int ask_over(void *u, int64_t id) { (void)u; return id == 90 ? YC_WORK_MERGED : id == 91 ? YC_WORK_DROPPED : -1; }
static bool ask_said(void *u, const char *words_, int64_t *thread, int *seq) {
    const person *p = u;
    *thread = 7;
    *seq = 3;
    return p->message && in(words_, p->message);
}
static int64_t ask_where(void *u, yyjson_val *item, char **no) {
    (void)u;
    const char *p = yyjson_get_str(yyjson_obj_get(item, "project"));
    if (!p || !strcmp(p, "api")) return 1;
    if (!strcmp(p, "web")) return 2;
    *no = yb_strdup("project: there is no such member");
    return 0;
}
static char *ask_who(void *u, const char *name, char **no) {
    (void)u;
    if (!strcmp(name, "cheap")) return yb_strdup("{\"agent\":\"cheap\"}");
    *no = yb_strdup("who: there is no such role or agent");
    return NULL;
}

static bool themselves;   /* the calls are the person's own, not an agent's */

/* json read and, when `done`, done: what is wrong with it, NULL nothing (malloc'd) */
static char *call(yc_lead *l, const char *json, const char *message, bool spoke, bool only_add, int64_t *last) {
    person p = { message };
    const yc_change_ask ask = { .lead = l, .only_add = only_add, .person_spoke = spoke, .person = themselves, .u = &p, .over = ask_over, .said = ask_said, .where = ask_where, .who = ask_who };
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    CHECK(d != NULL);
    yc_changes c;
    yb_buf no = { 0 };
    const bool ok = yc_changes_read(yyjson_doc_get_root(d), &ask, &c, &no);
    CHECK(ok == !no.len);
    if (ok && last) yc_changes_do(l, &c, last, 1000);
    yc_changes_free(&c);
    yyjson_doc_free(d);
    if (ok) { yb_buf_free(&no); return NULL; }
    return yb_buf_take(&no);
}

static bool refused(yc_lead *l, const char *json, const char *message, bool spoke, const char *with) {
    const int n = l->nworks;
    char *no = call(l, json, message, spoke, false, NULL);
    const bool yes = no && strstr(no, with) && l->nworks == n;
    if (!yes) printf("  refused: %s\n", no ? no : "(it was not)");
    free(no);
    return yes;
}
static bool taken(yc_lead *l, const char *json, const char *message, bool spoke, int64_t *last) {
    char *no = call(l, json, message, spoke, false, last);
    if (no) printf("  %s\n", no);
    free(no);
    return !no;
}

/* ---- how the list goes on ---- */

static bool order(const yc_lead *l, const char *want) {   /* the items' numbers, a space between */
    char is[YC_WORKS_MAX * 5] = "";
    for (int i = 0; i < l->nworks; i++) snprintf(is + strlen(is), sizeof is - strlen(is), "%s%lld", i ? " " : "", (long long)l->works[i]->id);
    for (int i = 1; i < l->nworks; i++) if (l->works[i]->place <= l->works[i - 1]->place) return false;
    if (!strcmp(is, want)) return true;
    printf("  the order is %s\n", is);
    return false;
}

static void going(void) {
    /* by itself, once it has a main conversation: what the person asked for, not an idea, not what they put off; stopped: what is told to start */
    yc_lead *l = list_new(YC_LEAD_AUTO, 0);
    yc_work *a = put(l, 1, YC_WORK_IDEA, "a"), *b = put(l, 2, YC_WORK_QUEUED, "b"), *c = put(l, 3, YC_WORK_QUEUED, "c"), *d = put(l, 4, YC_WORK_QUEUED, "d");
    CHECK(yc_lead_mode(l) == YC_LEAD_HAND && yc_lead_by_hand(l) && waits(l, b, YC_FOR_PERSON, YC_WAIT_START, 0) && !yc_lead_next(l));
    l->thread = 7;
    CHECK(yc_lead_mode(l) == YC_LEAD_AUTO && !yc_lead_by_hand(l) && waits(l, a, YC_FOR_PERSON, YC_WAIT_YES, 0) && yc_lead_next(l) == b && !yc_lead_for_person(l) && !yc_lead_rests(l));
    CHECK(yc_work_on(l, b, YC_WE_LATER) && yc_lead_next(l) == c);
    c->flags |= YC_WORKF_GO;
    l->changed = false;
    CHECK(yc_lead_pause(l, true) && l->changed && l->paused && !(c->flags & YC_WORKF_GO) && yc_lead_paused(l) == YC_LEAD_PAUSED && waits(l, c, YC_FOR_PERSON, YC_WAIT_PAUSE, 0) && !yc_lead_next(l) && !yc_lead_pause(l, true));
    CHECK(!yc_work_asks(l, c) && !yc_lead_for_person(l) && yc_lead_rests(l));                 /* (they stopped it: they know) */
    CHECK(yc_work_on(l, d, YC_WE_GO) && yc_lead_next(l) == d && !yc_lead_rests(l) && waits(l, c, YC_FOR_PERSON, YC_WAIT_PAUSE, 0));   /* ... but for this one */
    CHECK(yc_lead_pause(l, false) && !l->paused && yc_lead_next(l) == c && !yc_lead_pause(l, false));
    d->flags = 0;
    /* by hand: what had been told to start is not, any more; by itself again: those that were told to come first */
    CHECK(yc_work_on(l, c, YC_WE_GO) && yc_lead_go_by(l, YC_LEAD_HAND) && !(c->flags & YC_WORKF_GO) && !yc_lead_next(l) && !yc_lead_go_by(l, YC_LEAD_HAND) && waits(l, c, YC_FOR_PERSON, YC_WAIT_START, 0));
    CHECK(!yc_lead_pause(l, true) && !l->paused && yc_work_on(l, d, YC_WE_GO) && yc_lead_pause(l, true) && !l->paused && !(d->flags & YC_WORKF_GO));   /* (nothing to stop there but what was told to) */
    CHECK(yc_work_on(l, d, YC_WE_GO) && yc_lead_next(l) == d && yc_lead_go_by(l, YC_LEAD_AUTO) && order(l, "1 2 4 3") && yc_lead_next(l) == d);
    CHECK(yc_lead_pause(l, true) && yc_lead_go_by(l, YC_LEAD_AUTO) && !l->paused);            /* (chosen anew: it goes on) */
    yc_lead_free(l);

    /* told to start where everything does: before the others, those of one call as they were named; and one handed over, which was begun already */
    l = list_new(YC_LEAD_AUTO, 7);
    int64_t last = 10;
    put(l, 1, YC_WORK_DOING, "1")->thread = 60; put(l, 2, YC_WORK_QUEUED, "2"); put(l, 3, YC_WORK_QUEUED, "3"); put(l, 4, YC_WORK_QUEUED, "4"); put(l, 5, YC_WORK_STUCK, "5");
    CHECK(taken(l, "{\"start\":[4,3]}", NULL, false, &last) && order(l, "1 4 3 2 5") && taken(l, "{\"start\":[2]}", NULL, true, &last) && order(l, "1 2 4 3 5"));
    CHECK(taken(l, "{\"start\":[5]}", NULL, false, &last) && order(l, "1 5 2 4 3") && yc_lead_hand(l, 6, 61, false) && order(l, "1 6 5 2 4 3") && yc_lead_hand(l, 7, 62, true) && order(l, "1 6 5 2 4 3 7"));
    yc_lead_free(l);

    /* one held up after another, none back in between: it stops by itself, and that is before the person as one thing, if anything is left that would have begun */
    l = list_new(YC_LEAD_AUTO, 7);
    yc_work *w[6];
    for (int i = 0; i < 6; i++) { w[i] = put(l, i + 1, YC_WORK_DOING, "w"); w[i]->thread = 70 + i; w[i]->report = yb_strdup("no network"); }
    CHECK(yc_work_on(l, w[0], YC_WE_FAIL) && l->nstuck == 1 && yc_work_on(l, w[1], YC_WE_FAIL) && l->nstuck == 2 && yc_work_on(l, w[2], YC_WE_END) && !l->nstuck);
    CHECK(yc_work_on(l, w[0], YC_WE_AGAIN) && yc_work_on(l, w[2], YC_WE_RETURN) && yc_work_on(l, w[2], YC_WE_FAIL) && yc_work_on(l, w[2], YC_WE_TURN) && yc_work_on(l, w[2], YC_WE_FAIL) && l->nstuck == 1);   /* (the same one twice) */
    w[3]->stopping = true;
    CHECK(yc_work_on(l, w[3], YC_WE_FAIL) && l->nstuck == 1);                                  /* (the main conversation stopped it) */
    l->changed = false;
    CHECK(yc_work_on(l, w[4], YC_WE_FAIL) && l->changed && yc_lead_paused(l) == YC_LEAD_GOES && yc_work_on(l, w[5], YC_WE_FAIL) && yc_lead_paused(l) == YC_LEAD_BROKEN);
    CHECK(yc_lead_next(l) == w[0]);                                                            /* (told to start again, before: it does) */
    w[0]->flags = 0;
    CHECK(waits(l, w[0], YC_FOR_PERSON, YC_WAIT_PAUSE, 0) && !yc_work_asks(l, w[0]) && yc_lead_for_person(l) == 1 && !yc_lead_rests(l));   /* (those held up are the main conversation's to see to) */
    char *json = yc_lead_json(l);
    yc_lead *r = list_new(YC_LEAD_AUTO, 7);
    yc_lead_from_json(r, json);
    CHECK(json && !strcmp(json, "{\"together\":1,\"stuck\":[3,5,6]}") && r->nstuck == 3 && r->stuck[2] == 6 && yc_lead_paused(r) == YC_LEAD_BROKEN);
    yc_lead_from_json(r, "{\"stuck\":[1,2,3,4,\"5\",-1]}");
    CHECK(r->nstuck == YC_LEAD_ROW && r->stuck[2] == 3);
    yc_lead_from_json(r, "{\"stuck\":7}");
    CHECK(!r->nstuck);
    free(json);
    yc_lead_free(r);
    CHECK(taken(l, "{\"judge\":[{\"id\":6,\"verdict\":\"return\",\"wrong\":\"try again\"}]}", NULL, false, &last) && yc_work_on(l, w[5], YC_WE_TURN) && yc_work_on(l, w[5], YC_WE_END) && yc_lead_paused(l) == YC_LEAD_GOES && yc_lead_next(l) == w[0]);   /* one of them is back: it goes on */
    for (int i = 1; i < 5; i++) { if (w[i]->state == YC_WORK_STUCK) yc_work_on(l, w[i], YC_WE_AGAIN); w[i]->state = YC_WORK_DOING; w[i]->thread = 80 + i; }
    CHECK(yc_work_on(l, w[1], YC_WE_FAIL) && yc_work_on(l, w[2], YC_WE_FAIL) && yc_work_on(l, w[3], YC_WE_FAIL) && l->nstuck == 2 && (w[3]->stopping = false, yc_work_on(l, w[4], YC_WE_FAIL)) && yc_lead_paused(l) == YC_LEAD_BROKEN);
    CHECK(yc_lead_pause(l, false) && !l->nstuck && yc_lead_next(l) == w[0]);                   /* or the person says so */
    l->mode = YC_LEAD_HAND;
    for (int i = 1; i < 5; i++) { yc_work_on(l, w[i], YC_WE_AGAIN); w[i]->state = YC_WORK_DOING; w[i]->thread = 90 + i; yc_work_on(l, w[i], YC_WE_FAIL); }
    CHECK(!l->nstuck);                                                                         /* (by hand each is begun by somebody who looks) */
    yc_lead_free(l);

    /* what nobody would hear of otherwise: only the person can have the next one begin, and nothing else goes on */
    l = list_new(YC_LEAD_AUTO, 7);
    a = put(l, 1, YC_WORK_DONE, "a"); b = put(l, 2, YC_WORK_DOING, "b"); c = put(l, 3, YC_WORK_QUEUED, "c"); d = put(l, 4, YC_WORK_IDEA, "d");
    b->thread = 60;
    c->after[c->nafter++] = 1; c->after[c->nafter++] = 2;
    CHECK(!yc_work_asks(l, a) && !yc_lead_for_person(l) && !yc_lead_rests(l));                 /* b is not there yet */
    CHECK(yc_work_on(l, b, YC_WE_END) && yc_work_on(l, b, YC_WE_PASS) && yc_work_asks(l, a) && yc_work_asks(l, b) && yc_lead_for_person(l) == 2 && yc_lead_rests(l));
    b->flags |= YC_WORKF_LOOK;
    CHECK(waits(l, b, YC_FOR_PERSON, YC_WAIT_LOOK, 0) && yc_work_asks(l, b));
    CHECK(yc_lead_pause(l, true) && !yc_lead_for_person(l) && yc_lead_pause(l, false) && yc_lead_go_by(l, YC_LEAD_HAND) && !yc_lead_for_person(l) && yc_lead_go_by(l, YC_LEAD_AUTO));   /* (nothing would begin) */
    CHECK(yc_work_on(l, c, YC_WE_LATER) && !yc_lead_for_person(l) && yc_work_on(l, c, YC_WE_READY) && !yc_work_asks(l, d));
    c->after[0] = 4;
    CHECK(yc_work_asks(l, d) && !yc_work_asks(l, b) && yc_lead_for_person(l) == 1);            /* an idea that another one waits for */
    c->nafter = 0;
    CHECK(!yc_lead_for_person(l) && !yc_lead_rests(l) && yc_work_on(l, c, YC_WE_OPEN));
    c->thread = 61;
    c->making = false;
    c->permit = true;
    CHECK(yc_lead_rests(l) && yc_lead_asked(l) == 1 && yc_lead_for_person(l) == 1);
    yc_lead_free(l);

    /* what they took over or stopped they know of: from outside the list it calls them only where another one waits for it, and that would begin by itself */
    l = list_new(YC_LEAD_AUTO, 7);
    a = put(l, 1, YC_WORK_DOING, "a"); b = put(l, 2, YC_WORK_DOING, "b"); c = put(l, 3, YC_WORK_QUEUED, "c");
    a->thread = 60; b->thread = 61;
    a->flags = YC_WORKF_TAKEN; b->flags = YC_WORKF_HALT;
    CHECK(waits(l, a, YC_FOR_PERSON, YC_WAIT_TAKEN, 0) && waits(l, b, YC_FOR_PERSON, YC_WAIT_STOPPED, 0) && yc_work_asks(l, a) && yc_work_asks(l, b) && !yc_lead_for_person(l) && yc_lead_next(l) == c);
    c->after[c->nafter++] = 1;
    CHECK(yc_lead_for_person(l) == 1 && yc_lead_rests(l) && !yc_lead_next(l));
    c->after[c->nafter++] = 2;
    CHECK(yc_lead_for_person(l) == 2);
    CHECK(yc_work_on(l, c, YC_WE_LATER) && !yc_lead_for_person(l) && yc_work_on(l, c, YC_WE_READY) && yc_lead_for_person(l) == 2);
    CHECK(yc_lead_go_by(l, YC_LEAD_HAND) && !yc_lead_for_person(l));
    yc_lead_free(l);

    /* what set_work is asked of it: anyone who keeps it may stop it; the rest is the person's word. Put off: theirs too */
    l = list_new(YC_LEAD_AUTO, 7);
    put(l, 1, YC_WORK_QUEUED, "1"); a = put(l, 2, YC_WORK_QUEUED, "2"); b = put(l, 3, YC_WORK_DOING, "3"); b->thread = 60;
    CHECK(refused(l, "{\"run\":\"faster\"}", NULL, true, "run: it is \"stop\"") && refused(l, "{\"run\":1}", NULL, true, "run: it is") && refused(l, "{\"run\":null}", NULL, true, "nothing to do is given"));
    CHECK(refused(l, "{\"run\":\"go\"}", NULL, false, "only when the person says so") && refused(l, "{\"run\":\"auto\"}", NULL, false, "only when the person says so") && refused(l, "{\"run\":\"hand\"}", NULL, false, "only when the person says so"));
    CHECK(taken(l, "{\"run\":\"stop\"}", NULL, false, &last) && l->paused && refused(l, "{\"start\":[2]}", NULL, false, "the list is stopped: a new one starts when the person says so"));
    CHECK(taken(l, "{\"start\":[2]}", NULL, true, &last) && order(l, "2 1 3") && (a->flags & YC_WORKF_GO) && taken(l, "{\"run\":\"go\"}", NULL, true, &last) && !l->paused);
    CHECK(refused(l, "{\"run\":\"stop\",\"start\":[2]}", NULL, false, "the list is stopped") && taken(l, "{\"run\":\"stop\",\"start\":[2]}", NULL, true, &last) && l->paused && yc_lead_next(l) == NULL && (a->flags & YC_WORKF_GO));   /* (stopped first: this one all the same; there is no room) */
    CHECK(taken(l, "{\"run\":\"hand\",\"start\":[1]}", NULL, true, &last) && l->mode == YC_LEAD_HAND && !l->paused && !(a->flags & YC_WORKF_GO) && (l->works[1]->flags & YC_WORKF_GO));
    CHECK(refused(l, "{\"start\":[2]}", NULL, false, "started by hand") && taken(l, "{\"run\":\"auto\"}", NULL, true, &last) && l->mode == YC_LEAD_AUTO && order(l, "1 2 3"));
    char *no = call(l, "{\"run\":\"stop\"}", NULL, true, true, NULL);
    CHECK(no && strstr(no, "only the conversation that keeps this list"));
    free(no);
    CHECK(refused(l, "{\"change\":[{\"id\":2,\"later\":true}]}", NULL, false, "later: only the person puts off") && refused(l, "{\"change\":[{\"id\":2,\"later\":\"yes\"}]}", NULL, true, "later is true or false") && refused(l, "{\"change\":[{\"id\":2}]}", NULL, true, "nothing to change"));
    a->changed = false;   /* what is so already is no mistake, and changes nothing: agents say of each what `run` says of all */
    CHECK(taken(l, "{\"change\":[{\"id\":2,\"later\":false},{\"id\":3,\"later\":false}]}", NULL, false, &last) && !a->flags && !b->flags && !a->changed);
    CHECK(taken(l, "{\"run\":\"hand\",\"change\":[{\"id\":1,\"later\":true},{\"id\":2,\"later\":true},{\"id\":3,\"later\":true}]}", NULL, true, &last) && l->mode == YC_LEAD_HAND && !a->flags && !b->flags && !a->changed);
    CHECK(taken(l, "{\"run\":\"auto\",\"change\":[{\"id\":2,\"later\":false,\"title\":\"two\"}]}", NULL, true, &last) && l->mode == YC_LEAD_AUTO && !a->flags && a->changed && !strcmp(a->title, "two"));
    CHECK(refused(l, "{\"change\":[{\"id\":3,\"later\":true}]}", NULL, true, "later: it has been started") && taken(l, "{\"change\":[{\"id\":2,\"later\":true}]}", NULL, true, &last) && a->flags == YC_WORKF_LATER);
    CHECK(refused(l, "{\"change\":[{\"id\":2,\"later\":false}]}", NULL, false, "later: the person put it off") && taken(l, "{\"change\":[{\"id\":2,\"later\":false}]}", NULL, true, &last) && !a->flags);
    CHECK(taken(l, "{\"add\":[{\"title\":\"x\",\"done\":\"x\",\"said\":\"note it down\",\"later\":true},{\"title\":\"y\",\"done\":\"y\",\"later\":true},{\"title\":\"z\",\"done\":\"z\",\"later\":false,\"said\":\"do z\"}]}", "Note it down, and do z", true, &last));
    CHECK(l->nworks == 6 && l->works[3]->flags == YC_WORKF_LATER && l->works[4]->state == YC_WORK_IDEA && !l->works[4]->flags && l->works[5]->state == YC_WORK_QUEUED && !l->works[5]->flags);
    yc_lead_free(l);

    /* and in words, its first line: news of the list has it when it is another */
    l = list_new(YC_LEAD_AUTO, 7);
    const yc_lead_view v = { .keeper = true };
    static const char *const how[] = { "Items start by themselves, in this order, one at a time.\n", "Items start by themselves, in this order, up to 2 at once.\n", "The list is stopped: nothing new starts until the person says that it goes on. What is being done is finished.\n",
        "The list stopped by itself, as 3 items in a row were held up: nothing new starts until one of them is back, or the person says that it goes on.\n", "The person starts the items: each waits until they say so.\n" };
    char *was = NULL;
    for (int i = 0; i < 5; i++) {
        if (i == 1) { l->together = 2; put(l, 1, YC_WORK_QUEUED, "one"); }
        if (i == 2) l->paused = true;
        if (i == 3) { l->paused = false; l->nstuck = YC_LEAD_ROW; }
        if (i == 4) l->thread = 0;
        char *s = yc_lead_text(l, &v), *news = was ? yc_lead_news(was, s, ask_over, NULL) : NULL;
        CHECK(!strncmp(s, how[i], strlen(how[i])) && (i ? strstr(s, "\nThe list, in order (1 unfinished):\n#1 one | ") != NULL : !strcmp(s + strlen(how[i]), "The list is empty: nothing is left to do.\n")));
        CHECK(!was || (news && !strncmp(news, how[i], strlen(how[i]))));
        CHECK(i != 2 || strstr(s, "#1 one | waits: the list is stopped\n"));
        free(news);
        free(was);
        was = s;
    }
    free(was);
    yc_lead_free(l);
}

static void asking(void) {
    yc_lead *l = list_new(YC_LEAD_HAND, 7);
    int64_t last = 0;
    static const char three[] =
        "{\"add\":["
        "{\"ref\":\"a\",\"title\":\"标签的接口\",\"said\":\"给录像打标签\",\"done\":\"能加能删\",\"project\":\"api\",\"touches\":[\"./internal/tag\",\"migrations\"]},"
        "{\"ref\":\"b\",\"title\":\"按标签筛选\",\"said\":\"列表能按标签筛\",\"done\":\"点一个标签只剩它的\",\"project\":\"web\",\"after\":[\"a\"],\"look\":true,\"who\":\"cheap\"},"
        "{\"title\":\"分页\",\"done\":\"每页 50 条\"}],"
        "\"start\":[\"a\"],\"decided\":[{\"what\":\"删标签时录像上的也去掉\",\"why\":\"留着没用\",\"undo\":\"加一件\"}]}";
    CHECK(taken(l, three, "给录像打标签，列表能按标签筛。现在就开始", true, &last) && l->nworks == 3 && last == 3);
    if (l->nworks != 3) { yc_lead_free(l); return; }
    yc_work *a = l->works[0], *b = l->works[1], *c = l->works[2];
    CHECK(a->id == 1 && a->state == YC_WORK_QUEUED && a->source == YC_WORK_SAID && (a->flags & YC_WORKF_GO) && a->nsaid == 1 && a->said[0].thread == 7 && a->said[0].seq == 3);
    CHECK(a->touches && !strcmp(a->touches, "internal/tag\nmigrations") && a->project == 1 && a->created == 1000);
    CHECK(b->project == 2 && b->nafter == 1 && b->after[0] == 1 && (b->flags & YC_WORKF_LOOK) && b->who && !(b->flags & YC_WORKF_GO));
    CHECK(c->state == YC_WORK_IDEA && c->source == YC_WORK_ADDED && !c->nsaid);   /* (no words of the person's: an idea) */
    CHECK(yc_lead_next(l) == a);
    /* every mistake at once, and then nothing is done */
    char *no = call(l, "{\"add\":[{\"title\":\"\",\"what\":1,\"project\":\"x\"},3],\"change\":[{\"id\":77,\"title\":\"t\"},{\"id\":1}],\"judge\":[{\"id\":1,\"verdict\":\"maybe\"}],\"stop\":[1]}", NULL, true, false, &last);
    CHECK(no && strstr(no, "\"stop\" is not known") && l->nworks == 3 && last == 3);   /* (its own keys first: the rest may be meant otherwise) */
    free(no);
    no = call(l, "{\"add\":[{\"title\":\"\",\"what\":1,\"project\":\"x\"},3],\"change\":[{\"id\":77,\"title\":\"t\"},{\"id\":1}],\"judge\":[{\"id\":2,\"verdict\":\"maybe\"}]}", NULL, true, false, &last);
    CHECK(no && strstr(no, "add 1: \"what\" is not known") && strstr(no, "add 1: title is empty") && strstr(no, "add 1: done is needed") && strstr(no, "add 1: project: there is no such member") &&
          strstr(no, "add 2: it is an object") && strstr(no, "change #77: there is no #77") && strstr(no, "change #1: nothing to change") && strstr(no, "judge #2: verdict is"));
    free(no);
    CHECK(refused(l, "{}", NULL, true, "nothing to do is given") && refused(l, "[]", NULL, true, "nothing to do is given") && refused(l, "{\"add\":3}", NULL, true, "it is a list"));
    /* words that are not the person's: an idea when added, refused for one that is there */
    CHECK(refused(l, "{\"change\":[{\"id\":3,\"said\":\"分页改成每页五十条\"}]}", "分页改成每页 20 条", true, "not in what the person wrote"));
    CHECK(refused(l, "{\"start\":[3]}", NULL, true, "nobody asked for it yet") && refused(l, "{\"start\":[2]}", NULL, false, "started by hand"));
    CHECK(taken(l, "{\"change\":[{\"id\":3,\"said\":\"分页改成每页 20 条\",\"done\":\"每页 20 条\",\"place\":1}],\"start\":[3]}", "分页改成每页 20 条，现在就做", true, &last));
    CHECK(c->state == YC_WORK_QUEUED && c->source == YC_WORK_SAID && c->nsaid == 1 && !strcmp(c->done, "每页 20 条") && l->works[0] == c && l->works[1] == a && c->place < a->place && a->place < b->place);
    /* waiting for each other */
    CHECK(refused(l, "{\"change\":[{\"id\":1,\"after\":[2]}]}", NULL, true, "wait for itself") && refused(l, "{\"change\":[{\"id\":1,\"after\":[1]}]}", NULL, true, "wait for itself"));
    CHECK(refused(l, "{\"add\":[{\"ref\":\"x\",\"title\":\"x\",\"done\":\"x\",\"after\":[\"y\"]},{\"ref\":\"y\",\"title\":\"y\",\"done\":\"y\",\"after\":[\"x\"]}]}", NULL, true, "add 1: after: it would wait for itself"));
    CHECK(taken(l, "{\"change\":[{\"id\":1,\"after\":[90]},{\"id\":2,\"after\":[\"#1\",1,\"3\"]}]}", NULL, true, &last) && !a->nafter && b->nafter == 2);   /* 90 is merged: nothing to wait for */
    CHECK(refused(l, "{\"change\":[{\"id\":1,\"after\":[91]}]}", NULL, true, "was dropped") && refused(l, "{\"change\":[{\"id\":1,\"after\":[92]}]}", NULL, true, "no #92"));
    /* what is over, what is not back, what is said twice */
    CHECK(refused(l, "{\"change\":[{\"id\":90,\"title\":\"t\"}]}", NULL, true, "finished and merged") && refused(l, "{\"drop\":[{\"id\":91,\"why\":\"no\"}]}", NULL, true, "was dropped"));
    CHECK(refused(l, "{\"judge\":[{\"id\":1,\"verdict\":\"pass\"}]}", NULL, true, "not back yet") && refused(l, "{\"change\":[{\"id\":1,\"title\":\"t\"}],\"drop\":[{\"id\":1,\"why\":\"no\"}]}", NULL, true, "one thing for each item"));
    CHECK(refused(l, "{\"change\":[{\"id\":2,\"after\":[1]}],\"drop\":[{\"id\":1,\"why\":\"no\"}]}", NULL, true, "another item wait for it"));
    /* being done */
    CHECK(yc_work_on(l, c, YC_WE_OPEN));
    c->thread = 60;
    CHECK(yc_work_on(l, c, YC_WE_OPENED) && yc_work_on(l, c, YC_WE_TURN));
    CHECK(refused(l, "{\"change\":[{\"id\":3,\"after\":[1]}]}", NULL, true, "it waits for no other") && refused(l, "{\"change\":[{\"id\":3,\"who\":\"cheap\"}]}", NULL, true, "for one that is held up") &&
          refused(l, "{\"change\":[{\"id\":3,\"place\":1}]}", NULL, true, "it has been started") && refused(l, "{\"start\":[3]}", NULL, true, "it has been started"));
    CHECK(taken(l, "{\"change\":[{\"id\":3,\"brief\":\"看 list.go\"}]}", NULL, false, &last) && c->state == YC_WORK_DOING && c->brief);
    CHECK(refused(l, "{\"drop\":[{\"id\":3,\"why\":\"no\"}]}", NULL, false, "when they say so"));
    /* back: returned twice, not three times */
    CHECK(yc_work_on(l, c, YC_WE_END));
    CHECK(refused(l, "{\"judge\":[{\"id\":3,\"verdict\":\"return\"}]}", NULL, false, "what is wrong") && refused(l, "{\"start\":[3]}", NULL, true, "judge it"));
    for (int i = 0; i < YC_WORK_BACKS; i++) CHECK(taken(l, "{\"judge\":[{\"id\":3,\"verdict\":\"return\",\"wrong\":\"还是 50 条\"}]}", NULL, false, &last) && c->state == YC_WORK_DOING && yc_work_on(l, c, YC_WE_END));
    /* told twice, and not there still: another conversation, in the same worktree; that one returned twice too: the person's to say */
    CHECK(taken(l, "{\"judge\":[{\"id\":3,\"verdict\":\"return\",\"wrong\":\"还是\"}]}", NULL, false, &last) && c->state == YC_WORK_QUEUED && !c->thread && c->was == 60 && (c->flags & YC_WORKF_GO) && c->backs == 3 && yc_lead_next(l) == c);
    CHECK(yc_work_on(l, c, YC_WE_OPEN));
    c->thread = 64;
    CHECK(yc_work_on(l, c, YC_WE_OPENED) && yc_work_on(l, c, YC_WE_END));
    for (int i = 0; i < YC_WORK_BACKS; i++) CHECK(taken(l, "{\"judge\":[{\"id\":3,\"verdict\":\"return\",\"wrong\":\"还是 50 条\"}]}", NULL, false, &last) && c->thread == 64 && yc_work_on(l, c, YC_WE_END));
    CHECK(refused(l, "{\"judge\":[{\"id\":3,\"verdict\":\"return\",\"wrong\":\"还是\"}]}", NULL, false, "returned 5 times already"));
    c->flags |= YC_WORKF_TAKEN;
    CHECK(refused(l, "{\"judge\":[{\"id\":3,\"verdict\":\"pass\"}]}", NULL, false, "took its conversation over"));
    c->flags &= ~(unsigned)YC_WORKF_TAKEN;
    c->flags |= YC_WORKF_LOOSE;   /* nothing of it is committed: neither passed nor, a third time, returned */
    CHECK(refused(l, "{\"judge\":[{\"id\":3,\"verdict\":\"pass\"}]}", NULL, false, "nothing of it is committed") && refused(l, "{\"judge\":[{\"id\":3,\"verdict\":\"return\",\"wrong\":\"commit it\"}]}", NULL, false, "ask the person") &&
          !strstr(no = call(l, "{\"judge\":[{\"id\":3,\"verdict\":\"return\",\"wrong\":\"commit it\"}]}", NULL, false, false, NULL), "pass it"));
    free(no);
    c->flags &= ~(unsigned)YC_WORKF_LOOSE;
    CHECK(taken(l, "{\"judge\":[{\"id\":3,\"verdict\":\"pass\",\"watch\":\"空的一页没试\"}]}", NULL, false, &last) && c->state == YC_WORK_DONE && c->watch);
    CHECK(refused(l, "{\"change\":[{\"id\":3,\"title\":\"t\"}]}", NULL, true, "it is finished") && refused(l, "{\"drop\":[{\"id\":3,\"why\":\"no\"}]}", NULL, true, "the person's to decide"));
    /* the person has more to say of it: whoever did it goes on. Merged since: with what is its own from there; its conversation gone: another one */
    CHECK(refused(l, "{\"change\":[{\"id\":3,\"said\":\"没说过\"}]}", "别的", true, "not in what the person wrote") && refused(l, "{\"change\":[{\"id\":3,\"said\":\"空的也要\",\"after\":[1]}]}", "空的也要", true, "for one that has not begun"));
    CHECK(taken(l, "{\"change\":[{\"id\":3,\"said\":\"空的也要\"}]}", "空的也要", true, &last) && c->state == YC_WORK_DOING && c->thread == 64 && c->again == 1 && !c->backs && (c->untold & YC_WH_SAID));
    c->untold = 0; c->told = c->nsaid; c->again = 0;
    yb_replace(&c->base, "b0"); yb_replace(&c->tip, "t1");
    CHECK(yc_work_on(l, c, YC_WE_END) && yc_work_on(l, c, YC_WE_PASS));
    c->state = YC_WORK_MERGED;   /* (as one that was brought back: lead.c) */
    c->thread = 0;
    CHECK(yc_work_on(l, c, YC_WE_MORE) && c->state == YC_WORK_QUEUED && (c->flags & YC_WORKF_GO) && c->again == 2 && !strcmp(c->base, "t1") && !c->tip && !yc_work_on(l, c, YC_WE_MORE));
    CHECK(yc_work_on(l, c, YC_WE_OPEN));
    c->thread = 65; c->again = 0;
    CHECK(yc_work_on(l, c, YC_WE_OPENED) && yc_work_on(l, c, YC_WE_END) && yc_work_on(l, c, YC_WE_PASS) && c->state == YC_WORK_DONE);
    /* passed, and it does not hold after all (CI): returned without a word of the person's, counted, not without end; not merged in the same call */
#define RED "{\"judge\":[{\"id\":3,\"verdict\":\"return\",\"wrong\":\"CI: test_list failed\"}]"
    CHECK(refused(l, "{\"judge\":[{\"id\":3,\"verdict\":\"return\"}]}", NULL, false, "what is wrong") && refused(l, "{\"judge\":[{\"id\":3,\"verdict\":\"pass\"}]}", NULL, false, "it passed") &&
          refused(l, RED ",\"merge\":[3]}", NULL, true, "this call returns it") && c->state == YC_WORK_DONE);
    yb_replace(&c->tip, "t2");
    /* what is to follow a merge: with one only; kept while it is tried again, gone with the merge itself */
    CHECK(refused(l, "{\"then\":\"push\",\"start\":[1]}", NULL, true, "it goes with merge") && refused(l, "{\"merge\":[3],\"then\":7}", NULL, true, "then is a text"));
    CHECK(taken(l, "{\"merge\":[3],\"then\":\"推到 origin\"}", NULL, true, &last) && (c->flags & YC_WORKF_LAND) && c->then && !strcmp(c->then, "推到 origin"));
    CHECK(taken(l, "{\"merge\":[3]}", NULL, true, &last) && c->then);
    c->land = YC_LAND_STATE;
    CHECK(yc_work_on(l, c, YC_WE_LAND) && c->then);
    CHECK(taken(l, RED "}", NULL, false, &last) && !c->then && c->state == YC_WORK_DOING && c->thread == 65 && c->backs == 1 && c->again == 1 && !(c->flags & YC_WORKF_LAND) && !strcmp(c->base, "t1"));
    c->again = 0;
    CHECK(yc_work_on(l, c, YC_WE_END) && yc_work_on(l, c, YC_WE_PASS));
    c->state = YC_WORK_MERGED;
    CHECK(taken(l, RED "}", NULL, false, &last) && c->state == YC_WORK_DOING && c->thread == 65 && c->backs == 2 && c->again == 2 && !strcmp(c->base, "t2") && !c->tip);
    c->again = 0;
    CHECK(yc_work_on(l, c, YC_WE_END) && yc_work_on(l, c, YC_WE_PASS));
    c->thread = 0;   /* nobody is left who knows of it: another one, told by its brief */
    CHECK(taken(l, RED "}", NULL, false, &last) && c->state == YC_WORK_QUEUED && (c->flags & YC_WORKF_GO) && c->backs == 3 && !strncmp(c->brief, "It was done once. What is wrong", 31) && strstr(c->brief, "\nCI: test_list failed\n\nWhat it was begun from:\n看 list.go"));
    CHECK(yc_work_on(l, c, YC_WE_OPEN));
    c->thread = 65; c->again = 0;
    CHECK(yc_work_on(l, c, YC_WE_OPENED) && yc_work_on(l, c, YC_WE_END) && yc_work_on(l, c, YC_WE_PASS));
    c->backs = YC_WORK_BACKS_MOST;
    CHECK(refused(l, RED "}", NULL, false, "returned 5 times already: ask the person") && c->state == YC_WORK_DONE);
    c->flags |= YC_WORKF_TAKEN;
    CHECK(refused(l, RED "}", NULL, false, "took its conversation over") && !yc_work_on(l, c, YC_WE_RETURN));
    c->flags &= ~(unsigned)YC_WORKF_TAKEN;
#undef RED
    /* held up: someone else, or again; after YC_WORK_FAILS only when the person says so */
    CHECK(yc_work_on(l, a, YC_WE_OPEN));
    a->thread = 61;
    CHECK(yc_work_on(l, a, YC_WE_OPENED) && yc_work_on(l, a, YC_WE_FAIL));
    CHECK(taken(l, "{\"change\":[{\"id\":1,\"who\":\"cheap\"}]}", NULL, false, &last) && a->state == YC_WORK_QUEUED && a->was == 61 && !a->thread && yc_lead_next(l) == a);
    CHECK(yc_work_on(l, a, YC_WE_OPEN) && yc_work_on(l, a, YC_WE_FAIL) && !a->thread);
    CHECK(refused(l, "{\"judge\":[{\"id\":1,\"verdict\":\"return\",\"wrong\":\"x\"}]}", NULL, false, "its conversation is gone") && taken(l, "{\"start\":[1]}", NULL, false, &last) && yc_work_on(l, a, YC_WE_OPEN) && yc_work_on(l, a, YC_WE_FAIL));
    a->thread = 62;   /* ... as with going on where it was */
    CHECK(refused(l, "{\"judge\":[{\"id\":1,\"verdict\":\"return\",\"wrong\":\"go on\"}]}", NULL, false, "held up 3 times") && !a->backs);
    a->thread = 0;
    CHECK(a->fails == YC_WORK_FAILS && refused(l, "{\"start\":[1]}", NULL, false, "held up 3 times") && refused(l, "{\"change\":[{\"id\":1,\"who\":\"cheap\"}]}", NULL, false, "held up 3 times") &&
          taken(l, "{\"start\":[1]}", NULL, true, &last));
    /* dropped by the one that keeps the list: only what nobody asked for */
    CHECK(taken(l, "{\"add\":[{\"title\":\"顺手的\",\"done\":\"x\"}]}", NULL, false, &last) && last == 4 && taken(l, "{\"drop\":[{\"id\":4,\"why\":\"没必要\"}]}", NULL, false, &last));
    yc_lead_sweep(l);
    CHECK(!yc_lead_work(l, 4) && taken(l, "{\"drop\":[{\"id\":2,\"why\":\"TA 说不要了\"}]}", NULL, true, &last) && b->state == YC_WORK_DROPPED && b->ended == 1000);
    yc_lead_sweep(l);
    /* one that does not keep the list: adds only */
    no = call(l, "{\"add\":[{\"title\":\"x\",\"done\":\"x\"}],\"start\":[1]}", NULL, true, true, NULL);
    CHECK(no && strstr(no, "only the conversation that keeps this list"));
    free(no);
    /* paths, names, numbers that are none */
    CHECK(refused(l, "{\"add\":[{\"title\":\"x\",\"done\":\"x\",\"touches\":[\"/etc\"]}]}", NULL, true, "from the repository's top") && refused(l, "{\"add\":[{\"title\":\"x\",\"done\":\"x\",\"touches\":[\"../b\"]}]}", NULL, true, "from the repository's top"));
    CHECK(refused(l, "{\"add\":[{\"title\":\"x\",\"done\":\"x\",\"who\":\"nobody\"}]}", NULL, true, "no such role") && refused(l, "{\"change\":[{\"id\":\"one\",\"title\":\"t\"}]}", NULL, true, "an item's number") &&
          refused(l, "{\"change\":[{\"title\":\"t\"}]}", NULL, true, "is needed (id)") && refused(l, "{\"change\":[{\"id\":-1,\"title\":\"t\"}]}", NULL, true, "an item's number"));
    CHECK(taken(l, "{\"add\":[{\"title\":\"a\\nb\\u0007c\",\"done\":\"x\",\"touches\":null,\"who\":null,\"said\":\"  \"}]}", NULL, true, &last) && !strcmp(l->works[l->nworks - 1]->title, "a b c"));
    yc_lead_free(l);
}

/* what the person does to the list themselves: their words are theirs, theirs is the last word; the list holds together as ever */
static void the_person(void) {
    yc_lead *l = list_new(YC_LEAD_HAND, 7);
    int64_t last = 0;
    CHECK(taken(l, "{\"add\":[{\"ref\":\"a\",\"title\":\"a\",\"done\":\"d\"},{\"title\":\"b\",\"done\":\"d\",\"after\":[\"a\"]}]}", NULL, false, &last) && refused(l, "{\"add\":[{\"title\":\"c\"}]}", NULL, true, "done is needed"));
    themselves = true;
    yc_work *a = l->works[0], *b = l->works[1];
    CHECK(taken(l, "{\"add\":[{\"title\":\"c\",\"said\":\"c, and quickly\"}]}", NULL, false, &last));
    yc_work *c = l->works[2];
    CHECK(c->source == YC_WORK_SAID && c->state == YC_WORK_QUEUED && c->nsaid == 1 && !c->said[0].thread && !c->done);
    CHECK(refused(l, "{\"add\":[{\"said\":\"x\"}]}", NULL, false, "a title is needed") && refused(l, "{\"add\":[{\"title\":\"x\",\"after\":[77]}]}", NULL, false, "no #77"));
    CHECK(taken(l, "{\"add\":[{\"title\":\"only that\"}]}", NULL, false, &last) && l->works[3]->source == YC_WORK_SAID && l->works[3]->state == YC_WORK_QUEUED && l->works[3]->nsaid == 1 && !strcmp(l->works[3]->said[0].text, "only that") && !l->works[3]->said[0].thread);   /* (only a title: their words, whatever becomes of the title) */
    CHECK(taken(l, "{\"drop\":[{\"id\":4}]}", NULL, false, &last));
    yc_lead_sweep(l);
    /* an idea started is one agreed to; done, returned as often as they like, and let go of after all */
    CHECK(taken(l, "{\"start\":[1]}", NULL, false, &last) && a->state == YC_WORK_QUEUED && a->source == YC_WORK_AGREED && (a->flags & YC_WORKF_GO) && yc_lead_next(l) == a);
    CHECK(yc_work_on(l, a, YC_WE_OPEN));
    a->thread = 60;
    CHECK(yc_work_on(l, a, YC_WE_OPENED));
    for (int i = 0; i < YC_WORK_BACKS + 2; i++) CHECK(yc_work_on(l, a, YC_WE_END) && taken(l, "{\"judge\":[{\"id\":1,\"verdict\":\"return\",\"wrong\":\"smaller\"}]}", NULL, false, &last) && a->state == YC_WORK_DOING);
    CHECK(refused(l, "{\"judge\":[{\"id\":1,\"verdict\":\"return\",\"wrong\":\"smaller\"}]}", NULL, false, "not back yet"));
    CHECK(yc_work_on(l, a, YC_WE_END) && taken(l, "{\"judge\":[{\"id\":1,\"verdict\":\"pass\"}]}", NULL, false, &last) && a->state == YC_WORK_DONE);
    CHECK(taken(l, "{\"drop\":[{\"id\":1}]}", NULL, false, &last) && a->state == YC_WORK_DROPPED && b->gone == 1 && !b->nafter && !b->non);
    yc_lead_sweep(l);
    CHECK(refused(l, "{\"judge\":[{\"id\":1,\"verdict\":\"pass\"}]}", NULL, false, "no #1") && yc_work_waits(l, b).why == YC_WAIT_YES);
    CHECK(taken(l, "{\"start\":[2]}", NULL, false, &last) && yc_work_waits(l, b).why == YC_WAIT_GONE);
    themselves = false;
    /* back, and its conversation deleted: it can be judged, or given to another; and what was waiting for it knows what it stands on */
    CHECK(yc_work_on(l, c, YC_WE_GO) && yc_work_on(l, c, YC_WE_OPEN));
    c->thread = 61;
    CHECK(yc_work_on(l, c, YC_WE_OPENED) && yc_work_on(l, c, YC_WE_END) && !yc_work_on(l, c, YC_WE_AGAIN) && refused(l, "{\"start\":[3]}", NULL, true, "judge it"));
    CHECK(taken(l, "{\"change\":[{\"id\":2,\"after\":[3]}]}", NULL, false, &last) && !b->gone && b->nafter == 1);
    CHECK(yc_work_on(l, c, YC_WE_LOST) && c->state == YC_WORK_BACK && taken(l, "{\"start\":[3]}", NULL, false, &last) && c->state == YC_WORK_QUEUED && !c->thread && yc_work_on(l, c, YC_WE_OPEN));
    c->thread = 62;
    CHECK(yc_work_on(l, c, YC_WE_OPENED) && yc_work_on(l, c, YC_WE_END) && yc_work_on(l, c, YC_WE_PASS) && yc_work_on(l, c, YC_WE_MERGED) && !b->nafter && b->non == 1 && b->on[0] == 3);
    yc_lead_free(l);
}

/* handed over, and the person had told it there to wait: it begins when they say so, whatever else becomes of it -- not when the main conversation would have it, nor by itself */
static void their_word(void) {
#define DO(w, event) yc_work_on(l, w, YC_WE_##event)
#define HAS(w, all) ((w)->flags == (unsigned)(all))
    enum { WAITS = YC_WORKF_HALT | YC_WORKF_WAITS };
    yc_lead *l = list_new(YC_LEAD_AUTO, 7);
    int64_t last = 90;
    yc_work *h = yc_lead_hand(l, 1, 60, true);
    CHECK(DO(h, WAIT) && HAS(h, YC_WORKF_TELL | WAITS) && waits(l, h, YC_FOR_PERSON, YC_WAIT_HELD, 0) && yc_work_asks(l, h) && !yc_lead_running(l));
    CHECK(!DO(h, WAIT) && !DO(h, END) && !DO(h, FAIL) && !DO(h, HALT) && !DO(h, URGE) && !DO(h, OPEN) && !DO(h, NUDGE) && !DO(h, GO) && !DO(h, REDO) && !DO(h, PASS));
    CHECK(refused(l, "{\"start\":[1]}", NULL, false, "start #1: the person had told its conversation to wait: it begins when they say so"));
    CHECK(refused(l, "{\"change\":[{\"id\":1,\"who\":\"cheap\"}]}", NULL, false, "who: the person had told its conversation to wait: it begins when they say so"));
    CHECK(taken(l, "{\"change\":[{\"id\":1,\"done\":\"it is blue\"}]}", NULL, false, &last) && HAS(h, YC_WORKF_TELL | WAITS) && h->untold);
    /* not yet: they need not be asked about it again */
    CHECK(DO(h, LATER) && HAS(h, YC_WORKF_TELL | WAITS | YC_WORKF_LATER) && waits(l, h, YC_FOR_PERSON, YC_WAIT_LATER, 0) && !yc_work_asks(l, h) && refused(l, "{\"start\":[1]}", NULL, false, "the person put it off: it begins when they say so"));
    /* taken over by them, and given back with nothing said in it: as it was */
    CHECK(DO(h, TAKE) && waits(l, h, YC_FOR_PERSON, YC_WAIT_TAKEN, 0) && !DO(h, READY) && !DO(h, LATER) && DO(h, GIVE_BUSY) && HAS(h, YC_WORKF_TELL | WAITS | YC_WORKF_LATER));
    /* they say so, to the main conversation: it goes on itself, and what it was told of waiting is over */
    CHECK(taken(l, "{\"start\":[1]}", NULL, true, &last) && h->state == YC_WORK_DOING && h->thread == 60 && HAS(h, YC_WORKF_TELL | YC_WORKF_GOAHEAD) && waits(l, h, YC_FOR_WORKER, YC_WAIT_WORK, 0) && !DO(h, READY));
    CHECK(DO(h, TOLD) && DO(h, END) && DO(h, RETURN) && HAS(h, YC_WORKF_GOAHEAD) && DO(h, END) && DO(h, PASS) && DO(h, MERGED));
    yc_lead_sweep(l);
    /* it was told that it does an item, and says itself that it waits. Taken over, given back: not back; they speak to it: it goes on, by what they said */
    h = yc_lead_hand(l, 2, 61, true);
    CHECK(DO(h, TOLD) && DO(h, WAIT) && HAS(h, WAITS) && DO(h, TAKE) && DO(h, GIVE) && h->state == YC_WORK_DOING && waits(l, h, YC_FOR_PERSON, YC_WAIT_HELD, 0));
    CHECK(DO(h, LATER) && DO(h, TURN) && HAS(h, 0) && waits(l, h, YC_FOR_WORKER, YC_WAIT_WORK, 0) && DO(h, WAIT) && DO(h, READY) && HAS(h, YC_WORKF_GOAHEAD) && h->thread == 61);
    CHECK(DO(h, WAIT) && DO(h, TAKE) && DO(h, TURN) && HAS(h, YC_WORKF_TAKEN | YC_WORKF_GOAHEAD) && DO(h, GIVE) && h->state == YC_WORK_BACK && DO(h, DROP));
    yc_lead_sweep(l);
    /* another one is to do it: once they say so, that too. So when it is deleted */
    for (int gone = 0; gone < 2; gone++) {
        h = yc_lead_hand(l, 3 + gone, 62, true);
        CHECK(DO(h, WAIT) && (gone ? DO(h, LOST) : taken(l, "{\"change\":[{\"id\":3,\"who\":\"cheap\"}]}", NULL, true, &last)) && h->state == YC_WORK_QUEUED && HAS(h, YC_WORKF_TELL | YC_WORKF_LATER) && h->was == 62 && !h->thread && !yc_lead_next(l));
        CHECK(refused(l, gone ? "{\"start\":[4]}" : "{\"start\":[3]}", NULL, false, "the person put it off") && (gone ? DO(h, READY) : DO(h, GO)) && HAS(h, YC_WORKF_TELL | YC_WORKF_GO | YC_WORKF_GOAHEAD) && yc_lead_next(l) == h && DO(h, DROP));
        yc_lead_sweep(l);
    }
    /* sent back as nothing of it was committed, it says that it waits, and is deleted: what was wrong with that round is nothing of the one that begins anew */
    h = yc_lead_hand(l, 9, 65, true);
    CHECK(DO(h, TOLD) && DO(h, END));
    h->flags |= YC_WORKF_LOOSE;
    CHECK(DO(h, RETURN) && DO(h, WAIT) && HAS(h, WAITS | YC_WORKF_LOOSE) && DO(h, LOST) && h->state == YC_WORK_QUEUED && HAS(h, YC_WORKF_LATER) && DO(h, DROP));
    yc_lead_sweep(l);
    /* one that another takes over: not made before they say so, also where they start each by hand */
    l->mode = YC_LEAD_HAND;
    h = yc_lead_hand(l, 5, 63, false);
    CHECK(DO(h, LATER) && !yc_lead_next(l) && waits(l, h, YC_FOR_PERSON, YC_WAIT_LATER, 0) && DO(h, READY) && HAS(h, YC_WORKF_TELL | YC_WORKF_GO | YC_WORKF_GOAHEAD) && yc_lead_next(l) == h && DO(h, DROP));
    /* put off by them as any other: the main conversation does not start it by itself either; and that says nothing of waiting */
    l->mode = YC_LEAD_AUTO;
    yc_work *o = put(l, 6, YC_WORK_QUEUED, "o"), *s = put(l, 7, YC_WORK_DOING, "s");
    s->thread = 64;
    CHECK(DO(o, LATER) && refused(l, "{\"start\":[6]}", NULL, false, "the person put it off") && DO(o, READY) && HAS(o, 0) && DO(o, LATER) && taken(l, "{\"start\":[6]}", NULL, true, &last) && HAS(o, YC_WORKF_GO));
    CHECK(!DO(s, WAIT) && DO(s, HALT) && !DO(s, LATER) && !DO(s, READY) && refused(l, "{\"start\":[7]}", NULL, false, "the person stopped it: it goes on when they say so") && refused(l, "{\"change\":[{\"id\":7,\"who\":\"cheap\"}]}", NULL, false, "who: the person stopped it"));
    CHECK(taken(l, "{\"change\":[{\"id\":7,\"who\":\"cheap\"}]}", NULL, true, &last) && HAS(s, YC_WORKF_GO) && s->state == YC_WORK_QUEUED);   /* (one that they stopped had begun: with another it begins again) */
    yc_lead_free(l);
#undef HAS
#undef DO
}

/* what waits for the main conversation, and that says nothing of it: it is told once more, then it is the person's; asked of it anew when the item stands anew */
static void silence(void) {
#define ASKED (unsigned)(YC_WORKF_NUDGED | YC_WORKF_SILENT)
    yc_lead *l = list_new(YC_LEAD_HAND, 7);
    int64_t last = 90;
    yc_work *a = put(l, 1, YC_WORK_DOING, "a"), *b = put(l, 2, YC_WORK_QUEUED, "b"), *c = put(l, 3, YC_WORK_STUCK, "c"), *d = put(l, 4, YC_WORK_QUEUED, "d");
    a->thread = 50;
    c->thread = 51;
    b->flags = YC_WORKF_GO;
    c->report = yb_strdup("no room");
    CHECK(!yc_work_on(l, a, YC_WE_NUDGE) && !yc_work_on(l, a, YC_WE_SILENT) && !yc_work_on(l, b, YC_WE_NUDGE) && !yc_work_on(l, b, YC_WE_SILENT) && !yc_work_on(l, d, YC_WE_SILENT));   /* (they wait for others) */
    CHECK(yc_work_on(l, a, YC_WE_END) && yc_work_on(l, a, YC_WE_NUDGE) && a->state == YC_WORK_BACK && waits(l, a, YC_FOR_LEAD, YC_WAIT_JUDGE, 0) && !yc_work_on(l, a, YC_WE_NUDGE) && !yc_lead_for_person(l));
    CHECK(yc_work_on(l, a, YC_WE_SILENT) && a->flags == YC_WORKF_SILENT && waits(l, a, YC_FOR_PERSON, YC_WAIT_JUDGE, 0) && yc_work_asks(l, a) && yc_lead_for_person(l) == 1 && !yc_work_on(l, a, YC_WE_SILENT) && !yc_work_on(l, a, YC_WE_NUDGE));
    /* it is judged after all, by either; back anew, the main conversation is asked anew. Nobody reads there: the person's at once */
    CHECK(yc_work_on(l, a, YC_WE_RETURN) && !a->flags && yc_work_on(l, a, YC_WE_TURN) && yc_work_on(l, a, YC_WE_END) && waits(l, a, YC_FOR_LEAD, YC_WAIT_JUDGE, 0) && yc_work_on(l, a, YC_WE_SILENT));
    CHECK(yc_work_on(l, a, YC_WE_TAKE) && waits(l, a, YC_FOR_PERSON, YC_WAIT_TAKEN, 0) && !yc_work_on(l, a, YC_WE_NUDGE) && yc_work_on(l, a, YC_WE_GIVE) && !a->flags && waits(l, a, YC_FOR_LEAD, YC_WAIT_JUDGE, 0));
    a->left = 5;
    CHECK(yc_work_on(l, a, YC_WE_NUDGE) && yc_work_on(l, a, YC_WE_PASS) && a->state == YC_WORK_DONE && !a->flags && a->left == 0);
    /* held up: the same, until another one takes it over */
    CHECK(yc_work_on(l, c, YC_WE_NUDGE) && waits(l, c, YC_FOR_LEAD, YC_WAIT_STUCK, 0) && yc_work_on(l, c, YC_WE_SILENT) && waits(l, c, YC_FOR_PERSON, YC_WAIT_STUCK, 0) && yc_work_on(l, c, YC_WE_AGAIN) && !(c->flags & ASKED));
    c->flags = 0;
    /* what it was to build on is not done after all: so too, until that is settled, or it is so of yet another one */
    yc_work *e = put(l, 5, YC_WORK_QUEUED, "e");
    b->after[b->nafter++] = 4;
    b->after[b->nafter++] = 5;
    CHECK(!yc_work_on(l, b, YC_WE_NUDGE) && yc_work_on(l, d, YC_WE_DROP) && waits(l, b, YC_FOR_LEAD, YC_WAIT_GONE, 4) && yc_work_on(l, b, YC_WE_NUDGE) && yc_work_on(l, b, YC_WE_SILENT) && waits(l, b, YC_FOR_PERSON, YC_WAIT_GONE, 4));
    CHECK(yc_work_on(l, e, YC_WE_DROP) && !(b->flags & ASKED) && waits(l, b, YC_FOR_LEAD, YC_WAIT_GONE, 5) && yc_work_on(l, b, YC_WE_SILENT));
    CHECK(taken(l, "{\"change\":[{\"id\":2,\"after\":[]}]}", NULL, false, &last) && !b->gone && !(b->flags & ASKED) && waits(l, b, YC_FOR_APP, YC_WAIT_NOW, 0));
    yc_lead_sweep(l);
    /* enough to judge first: the main conversation's while one of them is, and nobody is asked for it by itself */
    yc_work *back[YC_WORK_PILE];
    for (int i = 0; i < YC_WORK_PILE; i++) back[i] = put(l, 10 + i, YC_WORK_BACK, "back");
    CHECK(waits(l, b, YC_FOR_LEAD, YC_WAIT_PILE, 0) && !yc_work_on(l, b, YC_WE_NUDGE) && !yc_work_on(l, b, YC_WE_SILENT));
    for (int i = 0; i < YC_WORK_PILE; i++) CHECK(waits(l, b, YC_FOR_LEAD, YC_WAIT_PILE, 0) && yc_work_on(l, back[i], YC_WE_SILENT));
    CHECK(waits(l, b, YC_FOR_PERSON, YC_WAIT_PILE, 0) && !yc_work_asks(l, b) && yc_lead_for_person(l) == YC_WORK_PILE);
    /* another main conversation: it is asked of all of it. None: there is nobody to tell */
    CHECK(yc_work_on(l, c, YC_WE_GO) && !yc_work_on(l, c, YC_WE_NUDGE));
    back[0]->changed = false;
    back[0]->left = 5;
    yc_lead_ask_anew(l);
    CHECK(back[0]->changed && back[0]->left == 0 && !yc_lead_for_person(l) && waits(l, back[0], YC_FOR_LEAD, YC_WAIT_JUDGE, 0) && waits(l, b, YC_FOR_LEAD, YC_WAIT_PILE, 0));
    l->thread = 0;
    CHECK(!yc_work_on(l, back[0], YC_WE_NUDGE) && !yc_work_on(l, back[0], YC_WE_SILENT) && waits(l, back[0], YC_FOR_PERSON, YC_WAIT_JUDGE, 0));
    l->thread = 7;

    /* what it is told: each in a line of the list's, what can be done with those that are there, and what to leave */
    const yc_lead_view v = { .keeper = true }, others = { .keeper = false };
    size_t at, n;
    back[0]->thread = 60;
    char *s = yc_lead_nudge(l, back, 1, &v, &at, &n);
    CHECK(strstr(s, "[From ycode: this item of the list still waits for you.") && strstr(s, "not a message of the person") && n == strlen("#10 back | back: waits for your verdict (thread 60)\n") && !strncmp(s + at, "#10 back | back: waits for your verdict (thread 60)\n", n));
    CHECK(strstr(s, "pass, or return with everything that is wrong") && !strstr(s, "held up") && !strstr(s, "cannot pass") && strstr(s, "Where you asked the person"));
    free(s);
    back[1]->flags = YC_WORKF_LOOSE;
    c->state = YC_WORK_STUCK;
    b->gone = 4;
    yc_work *these[] = { back[1], c, b };
    s = yc_lead_nudge(l, these, 3, &v, &at, &n);
    CHECK(strstr(s, "[From ycode: these 3 items of the list still wait for you.") && strstr(s, "#11 back | back, nothing of it committed: waits for your verdict\n#3 c | held up: no room") && strstr(s, "#2 b | what it was to build on, #4") && strstr(s, "cannot pass") && strstr(s, "What is held up"));
    free(s);
    yc_work *many[YC_WORKS_MAX];
    char title[YC_WORK_TITLE + 1];
    for (int i = 0; i + 3 <= YC_WORK_TITLE; i += 3) memcpy(title + i, "\xe5\xad\x97", 4);
    int nmany = 0;
    for (; l->nworks < YC_WORKS_MAX; nmany++) many[nmany] = put(l, 1000 + nmany, YC_WORK_BACK, title);
    s = yc_lead_nudge(l, many, nmany, &v, &at, &n);
    CHECK(strlen(s) < YC_LEAD_BACK + 1024 && n <= YC_LEAD_BACK + 64 && yb_utf8_valid(s, strlen(s)) && strstr(s, " more: worklist)\n\n"));
    free(s);
    /* ... and once it is the person's, in the list: that it still may */
    CHECK(yc_work_on(l, back[0], YC_WE_SILENT));
    s = yc_lead_text(l, &v);
    CHECK(strstr(s, "#10 back | back: to be judged (thread 60; put before the person, as you said nothing of it: your verdict still counts)\n"));
    free(s);
    s = yc_lead_text(l, &others);
    CHECK(strstr(s, "#10 back | back, to be judged (thread 60)\n") && !strstr(s, "verdict"));
    free(s);
    yc_lead_free(l);
#undef ASKED
}

/* what the one that does an item changed and did not commit: which of it is committed for it, and with which message */
static int64_t sizes(void *u, const char *path) { (void)u; return !strcmp(path, "film.mov") ? YC_LEAD_TAKE_SIZE + 1 : 10; }
static bool has_path(const yc_picked *p, const char *path) { for (const char *at = p->take; at && at < p->take + p->ntaken; at += strlen(at) + 1) if (!strcmp(at, path)) return true; return false; }
#define GITS(s) (s), sizeof(s) - 1
/* what passed goes into the main branch (land.c): what is said of it, whose turn it is, what comes of it */
static void merging(void) {
#define DO(w, event) yc_work_on(l, w, YC_WE_##event)
    yc_lead *l = list_new(YC_LEAD_AUTO, 7);
    int64_t last = 9;
    l->together = 3;
    yc_work *a = put(l, 1, YC_WORK_DONE, "a"), *b = put(l, 2, YC_WORK_DONE, "b"), *c = put(l, 3, YC_WORK_QUEUED, "c"), *d = put(l, 4, YC_WORK_BACK, "d"), *e = put(l, 5, YC_WORK_DONE, "e");
    a->thread = 51; b->thread = 52; d->thread = 54;
    e->project = 2;
    b->flags = YC_WORKF_LOOK;
    CHECK(waits(l, a, YC_FOR_PERSON, YC_WAIT_MERGE, 0) && waits(l, b, YC_FOR_PERSON, YC_WAIT_LOOK, 0) && yc_lead_next(l) == c && !DO(c, LAND) && !DO(d, LAND) && !DO(a, UNLAND) && !DO(a, CATCH) && !DO(a, HOLDS));
    /* the main conversation names it when the person says so, no sooner; one that it passes in the same call as well */
    CHECK(refused(l, "{\"merge\":[1]}", NULL, false, "only when the person says so") && refused(l, "{\"merge\":[4]}", NULL, true, "not judged") && refused(l, "{\"merge\":[3]}", NULL, true, "not passed") && refused(l, "{\"merge\":[77]}", NULL, true, "77"));
    CHECK(refused(l, "{\"merge\":[4],\"judge\":[{\"id\":4,\"verdict\":\"return\",\"wrong\":\"w\"}]}", NULL, true, "merge #4"));
    /* not one that this same call has go on, or drops (luna, 2026-12-30: told that both were done, it said so) */
    CHECK(refused(l, "{\"merge\":[1],\"change\":[{\"id\":1,\"said\":\"and an empty one\"}]}", "Merge it. And an empty one too", true, "this call has it go on") && a->state == YC_WORK_DONE && !a->nsaid);
    CHECK(refused(l, "{\"merge\":[1],\"drop\":[{\"id\":1,\"why\":\"w\"}]}", NULL, true, "this call drops it"));
    CHECK(taken(l, "{\"merge\":[2,4],\"judge\":[{\"id\":4,\"verdict\":\"pass\"}]}", NULL, true, &last) && d->state == YC_WORK_DONE && (b->flags & YC_WORKF_SEEN) && taken(l, "{\"merge\":[2]}", NULL, true, &last));
    /* one of a project at a time, in their order; nothing of that project begins meanwhile */
    CHECK(waits(l, b, YC_FOR_APP, YC_WAIT_LAND, 0) && waits(l, d, YC_FOR_ITEM, YC_WAIT_LANDS, 2) && waits(l, c, YC_FOR_ITEM, YC_WAIT_LANDS, 2) && !yc_lead_next(l) && DO(e, LAND) && waits(l, e, YC_FOR_APP, YC_WAIT_LAND, 0) && !DO(b, LAND));
    /* the main branch had moved: its owner looks, and it is merged when that ends well; nobody judges it again */
    CHECK(DO(b, CATCH) && b->state == YC_WORK_DOING && b->moved == 1 && waits(l, b, YC_FOR_WORKER, YC_WAIT_CATCH, 0) && waits(l, d, YC_FOR_ITEM, YC_WAIT_LANDS, 2) && !DO(b, LAND) && !DO(b, CATCH) && waits(l, c, YC_FOR_ITEM, YC_WAIT_CLASH, 2));
    CHECK(DO(b, TURN) && DO(b, HOLDS) && b->state == YC_WORK_DONE && waits(l, b, YC_FOR_APP, YC_WAIT_LAND, 0) && !DO(b, HOLDS));
    /* ... it does not: to be judged as any other, and merged once it passes */
    CHECK(DO(b, CATCH) && b->moved == 2 && DO(b, END) && b->state == YC_WORK_BACK && !(b->flags & YC_WORKF_CATCH) && waits(l, b, YC_FOR_LEAD, YC_WAIT_JUDGE, 0) && waits(l, d, YC_FOR_APP, YC_WAIT_LAND, 0));
    CHECK(DO(b, RETURN) && DO(b, END) && DO(b, PASS) && waits(l, b, YC_FOR_APP, YC_WAIT_LAND, 0) && b->moved == 2);
    /* what is in the way: the person's, who is called; the others go on. Said once more, it is tried once more */
    b->land = YC_LAND_BUSY;
    CHECK(waits(l, b, YC_FOR_APP, YC_WAIT_BUSY, 0) && !yc_work_asks(l, b) && waits(l, d, YC_FOR_APP, YC_WAIT_LAND, 0));
    b->land = YC_LAND_DIRTY;
    b->unmerged = yb_strdup("a.c");
    CHECK(waits(l, b, YC_FOR_PERSON, YC_WAIT_UNMERGED, 0) && yc_work_asks(l, b) && waits(l, d, YC_FOR_APP, YC_WAIT_LAND, 0) && DO(b, LAND) && !b->land && !b->unmerged && !b->moved && waits(l, b, YC_FOR_APP, YC_WAIT_LAND, 0));
    /* they speak in it, take it over, stop it, want more of it: it is not to be merged unasked */
    CHECK(DO(b, TURN) && DO(b, UNLAND) && b->state == YC_WORK_DOING && !(b->flags & YC_WORKF_LAND) && DO(b, END) && DO(b, PASS) && waits(l, b, YC_FOR_PERSON, YC_WAIT_LOOK, 0));
    CHECK(DO(b, LAND) && DO(b, CATCH) && DO(b, HALT) && !(b->flags & (YC_WORKF_LAND | YC_WORKF_CATCH)) && DO(b, TURN) && !DO(b, HOLDS) && DO(b, END) && DO(b, PASS) && DO(b, LAND));
    CHECK(DO(b, TAKE) && !(b->flags & YC_WORKF_LAND) && !DO(b, LAND) && DO(b, GIVE) && b->state == YC_WORK_DONE && DO(b, LAND) && DO(b, MORE) && !(b->flags & YC_WORKF_LAND) && DO(b, END) && DO(b, PASS));
    /* its conversation is gone in the middle: another one's, and it stays to be merged */
    CHECK(DO(b, LAND) && DO(b, CATCH) && DO(b, LOST) && b->state == YC_WORK_STUCK && !b->thread && (b->flags & (YC_WORKF_LAND | YC_WORKF_CATCH)) == YC_WORKF_LAND && DO(b, AGAIN));
    CHECK(DO(b, DROP) && !(b->flags & YC_WORKF_LAND) && DO(d, MERGED) && !(d->flags & YC_WORKF_LAND) && DO(e, MERGED));
    a->flags |= YC_WORKF_EMPTY;   /* (nothing to merge: finished) */
    CHECK(taken(l, "{\"merge\":[1]}", NULL, true, &last) && a->state == YC_WORK_MERGED && a->ended);
    yc_lead_free(l);

    /* conflicts: marks at a line's beginning, all three of them in order */
#define MARKS(s) yc_lead_marks(s, sizeof s - 1)
    CHECK(MARKS("a\n<<<<<<< HEAD\nb\n=======\nc\n>>>>>>> master\n") && MARKS("<<<<<<<\r\n=======\r\n>>>>>>> x") && MARKS("<<<<<<< a\n||||||| b\n=======\n>>>>>>> c"));
    CHECK(!MARKS("Title\n=======\n") && !MARKS(" <<<<<<< a\n=======\n>>>>>>> b") && !MARKS(">>>>>>> a\n=======\n<<<<<<< b\n") && !MARKS("<<<<<<<< a\n=======\n>>>>>>> b\n") && !MARKS("<<<<<<< a\n=======") && !yc_lead_marks(NULL, 0));
    /* git's rows of what changed: the submodules' */
#define O1 "1111111111111111111111111111111111111111"
#define O2 "2222222222222222222222222222222222222222"
#define NO "0000000000000000000000000000000000000000"
    static const char raw[] = ":100644 100644 " O1 " " O2 " M\0a.c\0:160000 160000 " O1 " " O2 " M\0third party/x\0:000000 160000 " NO " " O2 " A\0new\0:160000 000000 " O1 " " NO " D\0old\0:160000 160000 " O1;
    yc_sub_at s[4];
    CHECK(yc_lead_subs(raw, sizeof raw - 1, s, 4) == 3 && !strcmp(s[0].path, "third party/x") && !strcmp(s[0].was, O1) && !strcmp(s[0].is, O2) && !strcmp(s[1].path, "new") && !s[1].was[0] && !strcmp(s[2].path, "old") && !s[2].is[0]);
    CHECK(yc_lead_subs(raw, sizeof raw - 1, s, 1) == 1 && !yc_lead_subs(NULL, 0, s, 4) && !yc_lead_subs(":160000 160000 x", 16, s, 4));
    /* what .gitmodules calls one, and its address */
    static const char mods[] = "submodule.lib/x.path\nthird party/x\0submodule.lib/x.url\nhttps://a.example/x.git\0submodule.a.b.path\nnew\0submodule.../../up.path\nup\0submodule./root.path\nroot\0submodule.lib/x.path";
    char *name, *url;
    yc_lead_sub_named(mods, sizeof mods - 1, "third party/x", &name, &url);
    CHECK(name && !strcmp(name, "lib/x") && url && !strcmp(url, "https://a.example/x.git"));
    free(name); free(url);
    yc_lead_sub_named(mods, sizeof mods - 1, "new", &name, &url);
    CHECK(name && !strcmp(name, "a.b") && !url);
    free(name);
    static const char *const none[] = { "up", "root", "third party", "" };
    for (int i = 0; i < 4; i++) { yc_lead_sub_named(mods, sizeof mods - 1, none[i], &name, &url); CHECK(!name && !url); }
    yc_lead_sub_named(NULL, 0, "new", &name, &url);
    CHECK(!name && !url);
    int n = 0;
    char *both = yc_lead_in_both("a\0b/c\0d\0e/\0", 11, "b/c\0e/f\0d\0", 11, 2, &n);
    CHECK(n == 3 && both && !strcmp(both, "b/c\nd"));
    free(both);
    CHECK(!yc_lead_in_both("a\0", 2, "b\0", 2, 5, &n) && !n && !yc_lead_in_both(NULL, 0, NULL, 0, 5, &n));

    /* what its owner is told; what it answers */
    yc_work w = { .id = 12 };
    char *t = yc_work_moved(&w, &(yc_moved){ .commits = 2, .log = "abc one\ndef two", .nboth = 1, .both = "a.c", .nconflicts = 1, .conflicts = "a.c" });
    CHECK(strstr(t, "#12") && strstr(t, "abc one") && strstr(t, "Files that both of you changed") && strstr(t, "In conflict:") && strstr(t, "do not commit") && strstr(t, "\"Not ready:\""));
    free(t);
    t = yc_work_moved(&w, &(yc_moved){ .commits = 1, .log = "abc one" });
    CHECK(strstr(t, "1 commit:") && !strstr(t, "conflict") && !strstr(t, "both of you"));
    free(t);
    t = yc_work_moved(&w, &(yc_moved){ 0 });
    CHECK(strstr(t, "otherwise than when you finished") && !strstr(t, "What came in"));
    free(t);
    CHECK(yc_work_unready("Not ready: the tests fail") && yc_work_unready("**Not ready:** x") && !yc_work_unready("It is ready.") && !yc_work_unready(NULL) && !yc_work_unready("It holds. Not ready: no"));
#undef DO
}

static void committing(void) {
#define O " N... 100644 100644 100644 0000000000000000000000000000000000000000 0000000000000000000000000000000000000000 "
#define SUB(how) "1 .M S" how " 160000 160000 160000 0000000000000000000000000000000000000000 0000000000000000000000000000000000000000 "
    yc_picked p;
    /* all that is otherwise than when it began, new ones too; not what was so then; and with a reason: a key, a film, a repository in it, a submodule with changes of its own */
    yc_work_pick(GITS("1 .M" O "src/a b.c\0" "1 .D" O "gone.c\0" "1 M." O "package-lock.json\0" "1 .M" O ".env\0" SUB(".M.") "sub\0" SUB("C..") "moved\0"
                      "? new.c\0" "? notes/left.txt\0" "? .env.local\0" "? .env.example\0" "? keys/server.pem\0" "? film.mov\0" "? nested/\0" "# branch.oid 1\0" "! ignored\0" "? cut"),
                 GITS("src/a b.c\0gone.c\0.env\0sub\0moved\0new.c\0.env.local\0.env.example\0keys/server.pem\0film.mov\0nested/x\0"), true, sizes, NULL, &p);
    CHECK(p.ntake == 6 && has_path(&p, "src/a b.c") && has_path(&p, "gone.c") && has_path(&p, ".env") && has_path(&p, "moved") && has_path(&p, "new.c") && has_path(&p, ".env.example") && !p.merging && p.before == 2);
    CHECK(p.nleft == 5 && !strcmp(p.left, "sub: a submodule, with changes in it that are not committed there\n.env.local: by its name, a key or a password is in it\nkeys/server.pem: by its name, a key or a password is in it\n"
                                          "film.mov: larger than 10 MB\nnested/: a repository of its own"));
    free(p.take); free(p.left);
    /* not known how it was: all of it. A rename, as another git may say it: both names. In the middle of a merge: said */
    yc_work_pick(GITS("2 R. N... 100644 100644 100644 0 0 R100 to.c\0from.c\0" "u UU N... 100644 100644 100644 100644 0 0 0 both.c\0" "? x\0"), NULL, 0, false, NULL, NULL, &p);
    CHECK(p.ntake == 3 && has_path(&p, "to.c") && has_path(&p, "from.c") && has_path(&p, "x") && p.merging && p.nleft == 1 && !strcmp(p.left, "both.c: a conflict that is not settled") && !p.before);
    free(p.take); free(p.left);
    /* what a tool made and nobody ignores: none of the new ones; what was there before and is changed, all the same */
    yb_buf lot = { 0 };
    yb_buf_append(&lot, GITS("1 .M" O "a.c\0"));
    for (int i = 0; i <= YC_LEAD_TAKE_NEW; i++) { char *row = yb_printf("? node_modules/%d.js", i); yb_buf_append(&lot, row, strlen(row) + 1); free(row); }
    yc_work_pick(lot.p, lot.len, NULL, 0, false, sizes, NULL, &p);
    CHECK(p.ntake == 1 && has_path(&p, "a.c") && p.nleft == YC_LEAD_TAKE_NEW + 1 && strstr(p.left, "node_modules/0.js: one of 2001 new files, too many to be committed unasked") && strlen(p.left) < YC_LEAD_TEXT);
    free(p.take); free(p.left);
    yb_buf_free(&lot);
    yc_work_pick(GITS("1 .M broken\0" "\0" "1\0" "?x\0" "? \0" "u \0"), NULL, 0, false, NULL, NULL, &p);
    CHECK(!p.ntake && !p.nleft && !p.take && !p.left);
    yc_work_pick(NULL, 0, NULL, 0, true, NULL, NULL, &p);
    CHECK(!p.ntake && !p.take);
    /* ... of git's other lists, its own */
    char rows[] = "1\t2\tmine.c\0" "3\t4\tits.c\0" "-\t-\tnew/x.png\0" "cut";
    size_t n = sizeof rows - 1;
    yc_work_own(rows, &n, 2, GITS("mine.c\0new/x.png\0"));
    CHECK(n == strlen("1\t2\tmine.c") + strlen("-\t-\tnew/x.png") + 2 && !memcmp(rows, "1\t2\tmine.c\0-\t-\tnew/x.png\0", n));

    /* the message, at the end of the account: as it is asked for, and as models write that */
    static const struct { const char *said, *message, *account; } EACH[] = {
        { "Did it.\n\nCommit message:\n\nMake it blue\n\nIt was red.\n", "Make it blue\n\nIt was red.", "Did it." },
        { "Did it.\n\n**Commit message:**\n```\nMake it blue\n```\n", "Make it blue", "Did it." },
        { "Did it.\n\n### Commit message\n\n```text\nMake it blue\n\n- all of it\n```\n\nNot tried: Windows.", "Make it blue\n\n- all of it", "Did it.\n\nNot tried: Windows." },
        { "\xe5\x81\x9a\xe5\xae\x8c\xe4\xba\x86\xe3\x80\x82\n\n\xe6\x8f\x90\xe4\xba\xa4\xe8\xaf\xb4\xe6\x98\x8e\xef\xbc\x9a\n\xe6\x94\xb9\xe6\x88\x90\xe8\x93\x9d\xe8\x89\xb2", "\xe6\x94\xb9\xe6\x88\x90\xe8\x93\x9d\xe8\x89\xb2", "\xe5\x81\x9a\xe5\xae\x8c\xe4\xba\x86\xe3\x80\x82" },
        { "Did it.\nCommit message: Make it blue", "Make it blue", "Did it." },
        { "Did it.\n\nCommit message: `Make it blue`", "Make it blue", "Did it." },
        { "Did it.\n\n**Commit message:** **Make `x` blue**\n", "Make `x` blue", "Did it." },
        { "Did it.\n\nCommit message:\n\"Make it blue\"\n", "Make it blue", "Did it." },
        { "Did it.\n\nCommit message:\n\n`x` is blue now\n\nNot `y`", "`x` is blue now\n\nNot `y`", "Did it." },
        { "Commit message: one\n\nDid more.\n\nCommit Message:\ntwo", "two", "Commit message: one\n\nDid more." },   /* (the last) */
        { "Did it. The commit message is at the end.\nCommit messages here are short.", NULL, "Did it. The commit message is at the end.\nCommit messages here are short." },
        { "Did it.\n\nCommit message:\n", NULL, "Did it." },
        { "Commit message:\n```\nMake it", "Make it", NULL },
        { "Committed as 38dd1d7.\nCommit: 38dd1d7", NULL, "Committed as 38dd1d7.\nCommit: 38dd1d7" },
        { "", NULL, NULL }, { NULL, NULL, NULL },
    };
    for (size_t i = 0; i < sizeof EACH / sizeof *EACH; i++) {
        char *account, *m = yc_work_message(EACH[i].said, &account);
        const bool ok = (EACH[i].message ? m && !strcmp(m, EACH[i].message) : !m) && (EACH[i].account ? account && !strcmp(account, EACH[i].account) : !account || !*account);
        if (!ok) printf("  (%zu: message \"%s\", account \"%s\")\n", i, m ? m : "none", account ? account : "none");
        CHECK(ok);
        free(m); free(account);
    }
#undef O
#undef SUB
}

/* the limits, each at it and past it */
static void bounds(void) {
    yc_lead *l = list_new(YC_LEAD_HAND, 7);
    int64_t last = 0;
    yb_buf b = { 0 };
    yb_buf_puts(&b, "{\"add\":[");
    for (int i = 0; i < YC_WORK_CHANGES; i++) yb_buf_puts(&b, i ? ",{\"title\":\"t\",\"done\":\"d\"}" : "{\"title\":\"t\",\"done\":\"d\"}");
    const size_t twenty = b.len;
    yb_buf_puts(&b, "]}");
    b.p = yb_realloc(b.p, b.len + 1);
    b.p[b.len] = 0;
    for (int i = 0; i < YC_WORKS_MAX / YC_WORK_CHANGES; i++) CHECK(taken(l, b.p, NULL, false, &last));
    CHECK(l->nworks == YC_WORKS_MAX && refused(l, b.p, NULL, false, "it holds 100") && !yc_lead_add(l, 999));
    b.len = twenty;
    yb_buf_puts(&b, ",{\"title\":\"t\",\"done\":\"d\"}]}");
    b.p = yb_realloc(b.p, b.len + 1);
    b.p[b.len] = 0;
    CHECK(refused(l, b.p, NULL, false, "21 changes in one call"));
    yb_buf_free(&b);
    char *big = yb_malloc(YC_WORK_BRIEF_MAX + 200);
    static const struct { const char *key; size_t most; const char *with; } texts[] = {
        { "said", YC_WORK_SAID_MAX, "copy the part" }, { "done", YC_WORK_DONE_MAX, "a line or two" }, { "brief", YC_WORK_BRIEF_MAX, "write it to a file" } };
    for (int i = 0; i < 3; i++) {
        for (int past = 0; past < 2; past++) {
            size_t n = (size_t)snprintf(big, YC_WORK_BRIEF_MAX, "{\"change\":[{\"id\":1,\"%s\":\"", texts[i].key);
            memset(big + n, 'x', texts[i].most + (size_t)past);
            strcpy(big + n + texts[i].most + (size_t)past, "\"}]}");
            if (past) CHECK(refused(l, big, NULL, false, texts[i].with));
            else if (i) CHECK(taken(l, big, NULL, false, &last));   /* (said: these are nobody's words) */
        }
    }
    /* a title is cut at a character */
    size_t n = (size_t)snprintf(big, YC_WORK_BRIEF_MAX, "{\"change\":[{\"id\":1,\"title\":\"x");
    for (int i = 0; i < 100; i++) n += (size_t)snprintf(big + n, 8, "字");
    strcpy(big + n, "\"}]}");
    CHECK(taken(l, big, NULL, false, &last) && strlen(l->works[0]->title) == 1 + 3 * ((YC_WORK_TITLE - 1) / 3) && yb_utf8_valid(l->works[0]->title, strlen(l->works[0]->title)));
    free(big);
    /* seventeen to wait for; as many of the person's words as it takes, and one more */
    CHECK(refused(l, "{\"change\":[{\"id\":100,\"after\":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17]}]}", NULL, false, "at most 16") && taken(l, "{\"change\":[{\"id\":100,\"after\":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,16]}]}", NULL, false, &last));
    for (int i = 0; i < YC_WORK_SAIDS; i++) CHECK(taken(l, "{\"change\":[{\"id\":2,\"said\":\"make it bigger\"}]}", "Make it bigger!", true, &last));
    CHECK(l->works[1]->nsaid == YC_WORK_SAIDS && refused(l, "{\"change\":[{\"id\":2,\"said\":\"make it bigger\"}]}", "Make it bigger!", true, "as many of the person's words"));
    yc_lead_free(l);
}

/* moved among those that come next: ideas, those put off and those started are not counted */
static void moving(void) {
    yc_lead *l = list_new(YC_LEAD_HAND, 7);
    int64_t last = 9;
    put(l, 1, YC_WORK_DOING, "1"); put(l, 2, YC_WORK_IDEA, "2"); put(l, 3, YC_WORK_QUEUED, "3"); put(l, 4, YC_WORK_QUEUED, "4")->flags = YC_WORKF_LATER;
    put(l, 5, YC_WORK_QUEUED, "5"); put(l, 6, YC_WORK_QUEUED, "6");
#define ORDER(a, b, c, d, e, f) (l->works[0]->id == a && l->works[1]->id == b && l->works[2]->id == c && l->works[3]->id == d && l->works[4]->id == e && l->works[5]->id == f)
    CHECK(taken(l, "{\"change\":[{\"id\":6,\"place\":1}]}", NULL, true, &last) && ORDER(1, 2, 6, 3, 4, 5));
    CHECK(taken(l, "{\"change\":[{\"id\":6,\"place\":2}]}", NULL, true, &last) && ORDER(1, 2, 3, 4, 6, 5));
    CHECK(taken(l, "{\"change\":[{\"id\":3,\"place\":50}]}", NULL, true, &last) && ORDER(1, 2, 4, 6, 5, 3));
    CHECK(taken(l, "{\"change\":[{\"id\":2,\"place\":3}]}", NULL, true, &last) && ORDER(1, 4, 6, 5, 2, 3));
    for (int i = 1; i < l->nworks; i++) CHECK(l->works[i]->place > l->works[i - 1]->place);
    yc_lead_free(l);
    l = list_new(YC_LEAD_HAND, 7);
    put(l, 1, YC_WORK_QUEUED, "1");
    CHECK(taken(l, "{\"change\":[{\"id\":1,\"place\":3}]}", NULL, true, &last) && l->nworks == 1 && l->works[0]->id == 1);   /* the only one */
    yc_lead_free(l);
}

/* ---- as it is kept ---- */

static void kept(void) {
    yc_lead *l = list_new(YC_LEAD_HAND, 7);
    yc_work *w = put(l, 5, YC_WORK_BACK, "a"), *r = put(l, 6, YC_WORK_BACK, "b");
    for (int k = 0; k < YC_WJS; k++) CHECK(!yc_work_json(w, k));               /* nothing there: no JSON */
    w->said[w->nsaid++] = (yc_said){ yb_strdup("\"quoted\"\n\xe5\xad\x97"), 7, 12 };
    w->said[w->nsaid++] = (yc_said){ yb_strdup("typed into the list"), 0, 0 };
    w->after[w->nafter++] = 3;
    w->after[w->nafter++] = 4;
    w->gone = 2;
    w->gone_title = yb_strdup("gone");
    w->report = yb_strdup("did it"); w->files = yb_strdup("a.c +1 -0\nb.c +2 -2"); w->watch = yb_strdup("w");
    w->branch = yb_strdup("ycode/x-5"); w->tree = yb_strdup("/a b/t5"); w->base = yb_strdup("abc"); w->tip = yb_strdup("def"); w->was = 44; w->main = yb_strdup("master");
    w->on[w->non++] = 1;
    for (int k = 0; k < YC_WJS; k++) {
        char *json = yc_work_json(w, k);
        yc_work_from_json(r, k, json);
        char *again = yc_work_json(r, k);
        CHECK(json && again && !strcmp(json, again));
        free(json); free(again);
    }
    CHECK(r->nsaid == 2 && r->said[0].seq == 12 && !r->said[1].thread && r->nafter == 2 && r->non == 1 && r->on[0] == 1 && r->gone == 2 && r->was == 44 && !strcmp(r->tree, "/a b/t5") && !strcmp(r->tip, "def") && !strcmp(r->main, "master"));
    yc_work_from_json(r, YC_WJ_SAID, "{\"text\":1}");
    yc_work_from_json(r, YC_WJ_WAITS, "{\"after\":[6,\"7\",-1,8],\"gone\":");   /* cut short: nothing of it */
    yc_work_from_json(r, YC_WJ_RESULT, NULL);
    CHECK(!r->nsaid && !r->nafter && !r->gone && !r->gone_title && !r->report);
    yc_work_from_json(r, YC_WJ_WAITS, "{\"after\":[6,\"7\",-1,8]}");            /* itself, no number, no item */
    CHECK(r->nafter == 1 && r->after[0] == 8);
    yc_lead_free(l);
}

static void plans(void) {   /* a conversation's plan, as its item keeps it */
    int done, of;
    const char *now;
    size_t n;
    char *s = yc_work_steps("[{\"content\":\"Look\\nround\",\"status\":\"completed\"},{\"content\":\"\"},{\"status\":\"pending\"},{\"content\":\"Mend it\",\"status\":\"in_progress\"},{\"content\":\"Try it\",\"status\":\"pending\"}]");
    CHECK(s && !strcmp(s, "+Look\n>Mend it\n-Try it"));
    CHECK(yc_work_step_at(s, &done, &of, &now, &n) && done == 1 && of == 3 && n == 7 && !strncmp(now, "Mend it", n));
    free(s);
    CHECK(yc_work_step_at("+a\n-b\n-c", &done, &of, &now, &n) && done == 1 && of == 3 && n == 1 && *now == 'b');
    CHECK(yc_work_step_at("+a\n+b", &done, &of, &now, &n) && done == 2 && of == 2 && !now && !n);
    CHECK(!yc_work_step_at(NULL, &done, &of, &now, &n) && !yc_work_step_at("", &done, &of, &now, &n));
    CHECK(!yc_work_steps(NULL) && !yc_work_steps("[]") && !yc_work_steps("{\"content\":1") && !yc_work_steps("[1,\"a\"]"));
    yb_buf b = { 0 };   /* more of them than are kept, each longer than is */
    yb_buf_puts(&b, "[");
    for (int i = 0; i < 60; i++) {
        yb_buf_puts(&b, i ? ",{\"content\":\"" : "{\"content\":\"");
        for (int k = 0; k < 100; k++) yb_buf_puts(&b, "\xe6\xad\xa5");
        yb_buf_puts(&b, "\"}");
    }
    yb_buf_puts(&b, "]");
    char *json = yb_buf_take(&b);
    s = yc_work_steps(json);
    CHECK(yc_work_step_at(s, &done, &of, &now, &n) && !done && of == YC_WORK_STEPS && n <= YC_WORK_STEP && yb_utf8_valid(s, strlen(s)));
    free(s);
    free(json);
}

/* ---- what agents are told ---- */

static const char *project_name(void *u, int64_t id) { (void)u; return id == 2 ? "record-web" : "record-api"; }

static int became(void *u, int64_t id) { (void)u; return id == 1 ? YC_WORK_MERGED : id == 2 ? YC_WORK_DROPPED : YC_WORK_QUEUED; }

static bool news(const char *was, const char *now, const char *want) {
    char *s = yc_lead_news(was, now, became, NULL);
    const bool ok = want ? s && !strcmp(s, want) : !s;
    if (!ok) fprintf(stderr, "  news: %s\n", s ? s : "(none)");
    free(s);
    return ok;
}

/* what the one who keeps the list is told of it before a message: only what is other than it saw */
static void changes(void) {
#define HOW "Items start by themselves, in this order, one at a time.\n"
    static const char was[] = HOW "The list, in order (4 unfinished):\n#1 a | being done (thread 7)\n#2 b | c | waits for the person to start it\n#3 d | x\n#4 e | y\n";
    CHECK(news(was, was, NULL) && news("The list is empty: nothing is left to do.\n", "The list is empty: nothing is left to do.\n", NULL));
    CHECK(news(was, HOW "The list, in order (3 unfinished):\n#3 d | other\n#4 e | y\n#9 new | z\n", "#1 a | merged\n#2 b | dropped\n#3 d | other\n#9 new | z\n"));   /* (how many there are is no news) */
    CHECK(news(was, "It is stopped.\nThe list, in order (3 unfinished):\n#1 a | being done (thread 7)\n#2 b | c | waits for the person to start it\n#3 d | x\n#4 e | y\n", "It is stopped.\n") && news(HOW "The list is empty.\n", HOW "The list is empty.\n", NULL));
#undef HOW
    CHECK(news(was, "#4 e | y\n#3 d | x\n", "#1 a | merged\n#2 b | dropped\nThe order is now: #4, #3\n"));   /* moved */
    CHECK(news(was, "#9 new | z\n#1 a | being done (thread 7)\n#2 b | c | waits for the person to start it\n#3 d | x\n#4 e | y\n", "#9 new | z\nThe order is now: #9, #1, #2, #3, #4\n"));   /* a new one before the others */
    CHECK(news(was, "#1 a | being done (thread 7)\n#2 b | c | waits for the person to start it\n#3 d | x\n(and 1 more: worklist with id for one of them)\n", NULL));   /* one left out for want of room is no news */
    CHECK(news("", "#5 a | x\n#5 a | x\n#bad\n# 6 b\n#99999999999999999999 c | x", "#5 a | x\n#5 a | x\n"));   /* no such text is made: read without harm */
}

/* what it ran, for who judges it: since its last change of a file; what only looks is left out, what failed is said */
static bool ran(const yc_item *it, int n, const char *want) {
    char *s = yc_work_ran(it, n);
    const bool ok = !strcmp(s, want);
    if (!ok) printf("  ran: %s\n", s);
    free(s);
    return ok;
}
static void runs(void) {
#define IT(k, what, t, st) { .kind = k, .text = { .p = what, .len = sizeof what - 1 }, .title = t, .status = st }
    yc_item it[] = { IT(IT_TOOL, "execute", "make old", TS_DONE), IT(IT_USER, "do it", NULL, 0), IT(IT_TOOL, "execute", "make test", TS_FAILED), IT(IT_TOOL, "edit", "a.c", TS_DONE), IT(IT_TOOL, "execute", "git diff a.c", TS_DONE),
                     IT(IT_TOOL, "execute", "cd /x/y && make\n  test", TS_DONE), IT(IT_TOOL, "execute", "cat a | head", TS_DONE), IT(IT_TOOL, "execute", "tools/lint.sh", TS_FAILED), IT(IT_TOOL, "execute", "sleep 9", TS_RUNNING), IT(IT_TEXT, "Done.", NULL, 0) };
    CHECK(ran(it, 10, "What it ran after it last changed a file, as ycode saw it, whatever its account says:\n  ok: make   test\n  FAILED: tools/lint.sh\n"));
    CHECK(ran(it, 5, "ycode saw it run nothing after it last changed a file.\n") && ran(it, 2, "ycode saw it run nothing that could show that it works.\n") && ran(NULL, 0, "ycode saw it run nothing that could show that it works.\n"));
    CHECK(ran(it, 3, "What it ran, as ycode saw it, whatever its account says:\n  FAILED: make test\n"));
    yc_item many[20];
    for (int i = 0; i < 20; i++) many[i] = (yc_item)IT(IT_TOOL, "execute", "make x", TS_DONE);
    char *s = yc_work_ran(many, 20);
    CHECK(strstr(s, "  (8 before these)\n") && strlen(s) < 12 * 220 + 200);
    free(s);
    /* what ycode kept running for it (agent/tasks.h): told in a message that is no new turn; not what began before the last change; over at once: the call's row */
#define ENDS(how, since) "{\"kind\":\"ended\",\"cmd\":\"make all\\n-j\",\"since\":" #since ",\"end\":\"" how "\"}"
#define AFTER "What it ran after it last changed a file, as ycode saw it, whatever its account says:\n"
    yc_item tk[] = { IT(IT_USER, "do it", NULL, 0), IT(IT_TOOL, "edit", "a.c", TS_DONE), IT(IT_TOOL, "other", "mcp__ycode__start_task", TS_DONE), IT(IT_USER, "over", NULL, 0), IT(IT_TEXT, "Done.", NULL, 0), IT(IT_USER, "more", NULL, 0) };
    for (int i = 0; i < 6; i++) tk[i].seq = i + 1;
    tk[3].input = "[" ENDS("done", 2) "," ENDS("error", 1) "," ENDS("late", 3) "," ENDS("stopped", 3) "]";
    CHECK(ran(tk, 5, AFTER "  ok: make all -j\n  FAILED: make all -j\n"));
    CHECK(ran(tk, 6, "ycode saw it run nothing that could show that it works.\n"));   /* (a new turn: judged already) */
    tk[3].input = "[" ENDS("done", 2) ",{\"kind\":\"more\"}]";   /* with something else: that begins a turn, and it counts still */
    CHECK(ran(tk, 5, "What it ran, as ycode saw it, whatever its account says:\n  ok: make all -j\n"));
    tk[2].input = "{\"command\":\"make quick\"}";
    tk[2].detail = "{\"own\":{\"t\":\"start_task\",\"end\":\"error\"}}";
    CHECK(ran(tk, 3, AFTER "  FAILED: make quick\n"));
    tk[2].detail = "{\"own\":{\"t\":\"start_task\",\"end\":\"late\"}}";
    tk[3].input = "[{\"kind\":\"ended\"";   /* not whole */
    CHECK(ran(tk, 3, "ycode saw it run nothing after it last changed a file.\n") && ran(tk, 5, "ycode saw it run nothing that could show that it works.\n"));
#undef AFTER
#undef ENDS
#undef IT
}

static void texts(void) {
    runs();
    for (int k = 0; k < 4; k++) {
        char *s = yc_lead_role_text(k & 1, k & 2);
        CHECK(yb_utf8_valid(s, strlen(s)) && strlen(s) < 2800 && strstr(s, "start_task watches it for you, with every_seconds") && !strstr(s, "one member of the group") == !(k & 1) && strstr(s, "set_work's merge") && strstr(s, "run no tests") && strstr(s, "You change no file of the project yourself."));
        free(s);
    }
    changes();
    yc_lead *l = list_new(YC_LEAD_HAND, 7);
    yc_lead_view v = { .keeper = true };
    char *s = yc_lead_text(l, &v);
    CHECK(strstr(s, "nothing is left to do"));
    free(s);
    /* full, every title as long as it may be, all of what an item can have: the list in its 8 KB, and what comes back in its 6 */
    char title[YC_WORK_TITLE + 1], *long_text = yb_malloc(YC_WORK_REPORT + 1);
    for (int i = 0; i + 3 <= YC_WORK_TITLE; i += 3) memcpy(title + i, "\xe5\xad\x97", 4);   /* 字 */
    for (unsigned i = 0; i + 3 <= YC_WORK_REPORT; i += 3) memcpy(long_text + i, "\xe5\xad\x97", 4);
    for (int i = 0; i < YC_WORKS_MAX; i++) {
        yc_work *w = put(l, 1000 + i, i % YC_WORK_MERGED, title);
        w->project = 1 + i % 2;
        w->thread = 500 + i;
        w->tree = yb_strdup("/Users/someone/projects/a product/record-web/.worktrees/t1234-tags");
        w->branch = yb_strdup("ycode/tags-filter-1234");
        yb_replace(&w->done, long_text);
        w->done[YC_WORK_DONE_MAX / 3 * 3] = 0;
        w->report = yb_strdup(long_text);
        for (; w->nsaid < YC_WORK_SAIDS; w->nsaid++) w->said[w->nsaid] = (yc_said){ yb_strdup(long_text), 7, 1 };
        yb_buf files = { 0 };
        for (int k = 0; k < 300; k++) { char one[80]; snprintf(one, sizeof one, "%ssrc/some/where/file%d.c +%d -%d", k ? "\n" : "", k, k, k); yb_buf_puts(&files, one); }
        w->files = yb_buf_take(&files);
    }
    v.project = project_name;
    s = yc_lead_text(l, &v);
    CHECK(strlen(s) <= YC_LEAD_TEXT && yb_utf8_valid(s, strlen(s)) && strstr(s, "100 unfinished") && strstr(s, " more: worklist with id") && strstr(s, "[record-web]"));
    free(s);
    for (int i = 0; i < YC_WORK_MERGED; i++) {
        yc_work *w = l->works[i];
        s = yc_work_text(l, w, &v);
        CHECK(yb_utf8_valid(s, strlen(s)) && strstr(s, "Done when: ") && strlen(s) < 26u << 10 && strstr(s, "Its own account: ") != NULL == (w->state != YC_WORK_STUCK));   /* (what is long is cut, each by itself: the account at the end stays) */
        free(s);
        size_t at, n;
        w->state = i & 1 ? YC_WORK_BACK : YC_WORK_STUCK;
        const yc_back k = { .project = "record-web", .facts = "It was Haiku, 12% of its context used, 4 min.", .said = long_text, .dirty = 3, .ahead = 2 };
        s = yc_work_back(w, &k, &at, &n);
        CHECK(yb_utf8_valid(s, strlen(s)) && at + n <= strlen(s) && n >= YC_LEAD_ACCOUNT - 3 && !memcmp(s + at, long_text, n) && strlen(s) <= YC_LEAD_BACK + YC_LEAD_ACCOUNT && strstr(s, "(cut here: worklist with id"));
        CHECK(strstr(s, "more)") && strstr(s, "Commits: 2.") && !strstr(s, "Judge it with set_work") == !(i & 1));
        free(s);
    }
    /* those that are over: 20 of them in the 8 KB of an answer */
    yc_work *over[20];
    for (int i = 0; i < 20; i++) { over[i] = l->works[i]; over[i]->state = i % 2 ? YC_WORK_DROPPED : YC_WORK_MERGED; over[i]->ended = i ? 1766700000 + i : 0; }
    s = yc_lead_over_text(over, 20, &v);
    CHECK(strlen(s) <= YC_LEAD_TEXT && yb_utf8_valid(s, strlen(s)) && !strncmp(s, "Finished, the last first:\n#1000 ", 32) && strstr(s, " | merged (thread 500)\n") && strstr(s, " | dropped 2025-12-2") && strstr(s, "[record-web]"));
    free(s);
    s = yc_work_text(l, over[1], &v);
    CHECK(strstr(s, " | dropped (thread 501)\n"));
    free(s);
    s = yc_lead_over_text(NULL, 0, &v);
    CHECK(!strcmp(s, "Nothing is finished yet.\n"));
    free(s);
    yc_lead_free(l);
    free(long_text);
    /* the order: the person's words as they are, the whole of them; what stands in a folder without git */
    l = list_new(YC_LEAD_HAND, 7);
    yc_work *w = put(l, 12, YC_WORK_DOING, "Filter by tag");
    w->said[w->nsaid++] = (yc_said){ yb_strdup("加个标签筛选\n点一下就行"), 7, 3 };
    w->brief = yb_strdup("Start at list.ts.");
    yc_order o = { .git = true, .driver = true, .project = "record-web", .was = 44, .before = "- #11 Tags (thread 40)\n", .intro = "A page to\nwatch recordings." };
    s = yc_work_order(w, &o);
    CHECK(strstr(s, "item #12") && strstr(s, "> 加个标签筛选\n> 点一下就行\n") && strstr(s, "Start at list.ts.") && strstr(s, "tell_driver") && strstr(s, "- Leave your changes in the files and do not commit them: when your turn ends, ycode commits them to this worktree's branch") && strstr(s, "after a line \"Commit message:\"") && !strstr(s, "sandbox") && strstr(s, "thread 44") &&
          strstr(s, "#11 Tags") && strstr(s, "  watch recordings.") && strstr(s, "\"record-web\""));
    /* its account in their language: named where their words say which, in the order and for the system prompt */
    CHECK(strstr(s, "what else you saw. Write it in Chinese, as the person does: they read it in the list.\n") && !strstr(s, "In the language of"));
    free(s);
    s = yc_work_reads(w);
    CHECK(s && !strncmp(s, "The person you work for reads Chinese. ", 39) && strstr(s, "write it in Chinese, whatever language"));
    free(s);
    yc_lead *en = list_new(YC_LEAD_HAND, 7);
    yc_work *e = put(en, 13, YC_WORK_DOING, "Filter by tag");
    s = yc_work_order(e, &o);
    CHECK(strstr(s, "what else you saw. In the language of the person's words.\n") && !strstr(s, "Write it in ") && !yc_work_reads(e));
    free(s);
    e->said[e->nsaid++] = (yc_said){ yb_strdup("filter by tag, please"), 7, 3 };
    CHECK(!yc_work_reads(e));
    e->said[e->nsaid++] = (yc_said){ yb_strdup("点一下就行"), 7, 4 };   /* (any of what they said) */
    s = yc_work_reads(e);
    CHECK(s && strstr(s, "reads Chinese"));
    free(s);
    e->nsaid = 1;
    free(e->said[1].text);
    yb_replace(&e->title, "タグで絞り込む");   /* (their words do not say it: its title, which is in their language) */
    s = yc_work_reads(e);
    CHECK(s && strstr(s, "reads Japanese"));
    free(s);
    yc_lead_free(en);
    s = yc_work_order(w, &(yc_order){ .git = false });
    CHECK(strstr(s, "in the project's own folder") && !strstr(s, "tell_driver") && !strstr(s, "thread ") && !strstr(s, "sandbox") && !strstr(s, "go-ahead"));
    free(s);
    /* taken over from another whose folder is gone; one it builds on */
    w->branch = yb_strdup("ycode/filter-44");
    s = yc_work_order(w, &(yc_order){ .git = true, .was = 44, .why = "the agent ended" });
    CHECK(strstr(s, "its folder is gone") && strstr(s, "on the branch ycode/filter-44") && strstr(s, "held up: the agent ended"));
    free(s);
    w->files = yb_strdup("src/a b.c +12 -3\nsrc/two.c +1 -0\nimg.png");
    w->watch = yb_strdup("Two pages\nare slow.");
    s = yc_work_before(w);
    CHECK(!strcmp(s, "- #12 Filter by tag\n  it changed src/a b.c, src/two.c, img.png\n  to keep in mind: Two pages are slow.\n"));
    free(s);
    /* what its conversation is told later: what is wrong, what changed; the person's words as they are */
    s = yc_work_word(w, "The list is empty.", false);
    CHECK(strstr(s, "the main conversation on item #12") && strstr(s, "The list is empty.") && strstr(s, "See to all of it") && !strstr(s, "It is done when"));
    free(s);
    s = yc_work_word(w, "太小了", true);
    CHECK(!strcmp(s, "太小了"));
    free(s);
    w->told = 1;
    w->said[w->nsaid++] = (yc_said){ yb_strdup("再加个清空"), 7, 5 };
    yb_replace(&w->done, "能清空");
    w->untold = YC_WH_SAID | YC_WH_DONE;
    s = yc_work_word(w, NULL, false);
    CHECK(strstr(s, "has changed, by the main conversation") && strstr(s, "> 再加个清空\n") && !strstr(s, "加个标签筛选") && strstr(s, "能清空") && !strstr(s, "To begin from"));
    free(s);
    s = yc_work_word(w, "太小了", true);
    CHECK(!strncmp(s, "太小了\n\n[From ycode", strlen("太小了\n\n[From ycode")) && strstr(s, "> 再加个清空\n"));
    free(s);
    /* more is said of one that was finished; merged since, it takes the main branch first. Another one that takes it over is told what was wrong */
    w->again = 1;
    s = yc_work_word(w, NULL, false);
    CHECK(strstr(s, "the person has more to say about item #12, which you finished. This") && strstr(s, "> 再加个清空\n") && !strstr(s, "main branch") && !strstr(s, "Bring what you have done"));
    free(s);
    w->again = 2;
    s = yc_work_word(w, NULL, false);
    CHECK(strstr(s, "finished, and which is in the main branch since.") && strstr(s, "Before anything else merge the main branch"));
    free(s);
    s = yc_work_word(w, "太小了", true);
    CHECK(!strncmp(s, "太小了\n\n[From ycode: the item is in the main branch since. Before", strlen("太小了\n\n[From ycode: the item is in the main branch since. Before")));
    free(s);
    s = yc_work_word(w, "CI: test_list failed", false);   /* it does not hold after all */
    CHECK(strstr(s, "on item #12, which you finished, and which is in the main branch since: it does not hold after all. This is not a message of the person") && strstr(s, "\n\nCI: test_list failed\n\nBefore anything else merge"));
    free(s);
    w->then = yb_strdup("推到 origin");
    s = yc_lead_in_main(w, "/p");
    CHECK(!strncmp(s, "[From ycode: item #12 is in the main branch now.", 48) && strstr(s, ", in /p\n") && strstr(s, "\n> 推到 origin\n\nDo it now."));
    free(s);
    yb_replace(&w->then, NULL);
    w->again = 1;
    s = yc_work_word(w, "CI: test_list failed", false);
    CHECK(strstr(s, "which you finished: it does not hold") && !strstr(s, "Before anything else merge"));
    free(s);
    w->again = 0;
    s = yc_work_order(w, &(yc_order){ .git = true, .was = 44, .here = true, .wrong = "Still 50.\nAnd slow." });
    CHECK(strstr(s, "returned to that one too often") && strstr(s, "  Still 50.\n  And slow.\n") && strstr(s, "Look at them first"));
    free(s);
    size_t at, n;
    s = yc_work_back(w, &(yc_back){ .dirty = 0, .ahead = 0 }, &at, &n);
    CHECK(strstr(s, "Nothing was changed") && strstr(s, "without a word") && !n);
    free(s);
    /* files changed, nothing committed: the one who does it is told, what it wrote until then is kept; still nothing: whoever judges it is told what that means */
    w->tree = yb_strdup("/p/.worktrees/tags");
    s = yc_work_urge(w, NULL, NULL);
    CHECK(strstr(s, "nothing of item #12 is committed") && strstr(s, "not a message of the person") && strstr(s, "  src/a b.c +12 -3\n  src/two.c +1 -0\n  img.png\n") && strstr(s, "/p/.worktrees/tags, branch ycode/filter-44") && strstr(s, "a sandbox keeps git from writing"));
    free(s);
    s = yc_work_urge(w, ".env: by its name, a key or a password is in it", NULL);
    CHECK(strstr(s, "  img.png\n\nycode does not commit this by itself:\n  .env: by its name, a key or a password is in it\n\nWhat is not committed cannot be merged"));
    free(s);
    s = yc_work_urge(w, "a: b", "error: gpg failed to sign the data\nfatal: failed to write commit object");
    CHECK(strstr(s, "\nycode could not commit it: error: gpg failed to sign the data fatal: failed to write commit object\n") && !strstr(s, "a: b"));
    free(s);
    s = yc_work_account("Did it.", "Committed.");
    CHECK(!strcmp(s, "Did it.\n\n---\n\nCommitted."));
    free(s);
    s = yc_work_account(NULL, "Committed.");
    CHECK(!strcmp(s, "Committed."));
    free(s);
    s = yc_work_account("Did it.", NULL);
    CHECK(!strcmp(s, "Did it.") && !yc_work_account(NULL, NULL) && !yc_work_account("", ""));
    free(s);
    char *longer = yb_malloc(YC_WORK_REPORT + 1);
    for (unsigned i = 0; i <= YC_WORK_REPORT; i += 3) memcpy(longer + i, "\xe5\xad\x97", i + 3 <= YC_WORK_REPORT ? 4 : 0);
    longer[YC_WORK_REPORT / 3 * 3] = 0;
    s = yc_work_account(longer, longer);
    CHECK(strlen(s) <= YC_WORK_REPORT && strlen(s) > YC_WORK_REPORT - 8 && yb_utf8_valid(s, strlen(s)) && strstr(s, "\n\n---\n\n"));
    free(s);
    s = yc_work_account(longer, "Committed.");
    CHECK(strlen(s) <= YC_WORK_REPORT && !strcmp(s + strlen(s) - 17, "\n\n---\n\nCommitted."));
    free(s);
    free(longer);
    w->state = YC_WORK_BACK;
    w->report = yb_strdup("It is there.");
    s = yc_work_back(w, &(yc_back){ .dirty = 0, .ahead = 1, .change = "Its change:\n\n```diff\n+x\n```" }, &at, &n);
    CHECK(strstr(s, "It is there.\n\nIts change:\n\n```diff\n+x\n```\n\nJudge it with set_work: ") && n == 12 && !memcmp(s + at, "It is there.", n));
    free(s);
    s = yc_work_back(w, &(yc_back){ .dirty = 2, .ahead = 1, .left = ".env: by its name, a key or a password is in it\nsub: a submodule", .nleft = 4, .before = 1, .hooks = true }, &at, &n);
    CHECK(strstr(s, "Commits: 1. Files changed and not committed: 2.\n") && strstr(s, "\nNot committed, and so not part of what would be merged:\n  .env: by its name, a key or a password is in it\n  sub: a submodule\n  (and 2 more)\n") &&
          strstr(s, "Not counted: 1 not committed either, and just so before it was begun") && strstr(s, "none of the repository's git hooks run"));
    free(s);
    s = yc_work_back(w, &(yc_back){ .dirty = 2, .ahead = 1, .left = "a: b", .nleft = 1, .cannot = "index.lock is there" }, &at, &n);
    CHECK(strstr(s, "ycode could not commit it: index.lock is there\n") && !strstr(s, "a: b") && !strstr(s, "Not counted") && !strstr(s, "hooks"));
    free(s);
    yb_replace(&w->report, NULL);
    w->flags |= YC_WORKF_LOOSE;
    s = yc_work_back(w, &(yc_back){ .dirty = 3, .ahead = 0 }, &at, &n);
    CHECK(strstr(s, "Commits: 0. Files changed and not committed: 3.") && strstr(s, "it cannot pass") && !strstr(s, "pass, or return"));
    free(s);
    const yc_lead_view v12 = { .keeper = true };
    s = yc_work_text(l, w, &v12);
    CHECK(strstr(s, " | back, nothing of it committed: waits for your verdict"));
    free(s);
    w->flags &= ~(unsigned)YC_WORKF_LOOSE;
    /* a conversation of the person's, handed over: it goes on with it itself, and is told what it is now, not what it knows */
    w = yc_lead_hand(l, 13, 70, true);
    yc_work_name(w, "登录页\n改版");
    CHECK(!strcmp(w->title, "登录页 改版"));
    w->said[w->nsaid++] = (yc_said){ yb_strdup("把登录页改成新样子"), 70, 1 };
    w->said[w->nsaid++] = (yc_said){ yb_strdup("按钮再大一点"), 70, 40 };
    w->tree = yb_strdup("/p/.worktrees/login");
    w->branch = yb_strdup("ycode/login");
    s = yc_work_order(w, &(yc_order){ .git = true, .driver = true, .same = true });
    CHECK(strstr(s, "handed this conversation over") && strstr(s, "it is item #13") && strstr(s, "# 登录页 改版\n") && strstr(s, "what you have done already counts") && !strstr(s, "把登录页改成新样子") && !strstr(s, "besides:") &&
          !strstr(s, "It is done when") && strstr(s, "- Its code is in /p/.worktrees/login, branch ycode/login. Leave your changes in the files and do not commit them") && strstr(s, "tell_driver"));
    CHECK(strstr(s, "What comes next depends on what they said here:\n\n- They wanted to see how") && strstr(s, "Handing this over is not their answer. End your turn with an answer that begins with \"Waiting for the person:\" and says") && strstr(s, "\n- Anything else: go on with what they asked for here until it is done;"));
    free(s);
    w->said[w->nsaid++] = (yc_said){ yb_strdup("加上记住我"), 7, 9 };   /* (to the main conversation, before it was told) */
    w->done = yb_strdup("记住我能用");
    s = yc_work_order(w, &(yc_order){ .git = false, .same = true });
    CHECK(strstr(s, "The person said besides:\n\n> 加上记住我\n") && !strstr(s, "按钮再大一点") && strstr(s, "It is done when:\n\n记住我能用") && strstr(s, "in the project's own folder, with no copy") && !strstr(s, "Its code is in"));
    free(s);
    yc_lead_view v13 = { .keeper = true };
    s = yc_work_text(l, w, &v13);
    CHECK(strstr(s, "in a conversation of their own (thread 70") && strstr(s, "handed that over. Of what they said there, the first and the last:\n") && strstr(s, "把登录页改成新样子"));
    free(s);
    s = yc_work_back(w, &(yc_back){ .dirty = 0, .ahead = 1 }, &at, &n);
    CHECK(strstr(s, "in a conversation of their own (thread 70") && !strstr(s, "to be done now") && strstr(s, "按钮再大一点"));
    free(s);
    /* they were asked about their word to wait, and said that it begins: whoever reads it is told so, the one that does it first */
    w->flags |= YC_WORKF_GOAHEAD;
    s = yc_work_order(w, &(yc_order){ .git = true, .same = true });
    CHECK(strstr(s, "already counts. They have said since that it is to be done now: where they said before to wait, or to show a plan first, that is over. If all of it is done") && !strstr(s, "Waiting for the person:"));
    free(s);
    s = yc_work_back(w, &(yc_back){ .dirty = 0, .ahead = 1 }, &at, &n);
    CHECK(strstr(s, "handed that over. They have said since that it is to be done now"));
    free(s);
    w->flags &= ~(unsigned)YC_WORKF_GOAHEAD;
    /* it waits for their word: the line says so, and what for when it said that itself; and what it is told when they say it */
    w->state = YC_WORK_DOING;
    w->thread = 70;
    w->flags |= YC_WORKF_HALT | YC_WORKF_WAITS;
    s = yc_lead_text(l, &v13);
    CHECK(strstr(s, "#13 登录页 改版 | the person had told its conversation to wait with it: begins when they say so (thread 70)\n"));
    free(s);
    yb_replace(&w->report, "your yes\nto the plan");
    s = yc_lead_text(l, &v13);
    CHECK(strstr(s, "begins when they say so; it waits for: your yes to the plan (thread 70)\n"));
    free(s);
    w->flags |= YC_WORKF_LATER;
    s = yc_lead_text(l, &v13);
    CHECK(strstr(s, "#13 登录页 改版 | put off by the person (thread 70)\n"));
    free(s);
    w->untold = 0;
    s = yc_work_begin(w);
    CHECK(!strcmp(s, "[From ycode: the person says that item #13 begins now. This is not a message of theirs.]\n\nWhat they said before of waiting, or of a plan first, is over: do it, and end your turn as you were told to."));
    free(s);
    w->untold = YC_WH_DONE;
    s = yc_work_begin(w);
    CHECK(strstr(s, "of theirs.]\n\nWhat is asked of it has changed as well:\n\nIt is done when:\n\n记住我能用\n\nWhat they said before of waiting"));
    free(s);
    w->untold = 0;
    w->flags &= ~(unsigned)(YC_WORKF_HALT | YC_WORKF_WAITS | YC_WORKF_LATER);
    yb_replace(&w->report, NULL);
    w->thread = 0;
    /* one that takes it over from another that had been told so: their words are the same, and so is what holds of them */
    s = yc_work_order(w, &(yc_order){ .git = true, .was = 71, .here = true });
    CHECK(strstr(s, "> 把登录页改成新样子\n") && strstr(s, "\n\nWhat comes next depends on what they said there:\n\n- They asked for it, and said nothing of waiting: do it") && strstr(s, "Another conversation (thread 71"));
    free(s);
    /* ... or another one takes over from it: where that worked, what is not here, what was said and done */
    w->nsaid = 2;
    free(w->said[2].text);
    yb_replace(&w->done, NULL);
    s = yc_work_order(w, &(yc_order){ .git = true, .theirs = true, .was = 70, .told = "WHAT WAS SAID\n", .left = "a b.c\nnew/", .nleft = 5 });
    CHECK(strstr(s, "item #13 of this project's list of work. This conversation is for it alone.") && strstr(s, "in another conversation (thread 70: read_thread)") && strstr(s, "go on from there.\n\nWhat comes next depends on what they said there:\n\n- They asked for it") && strstr(s, "in full: it is all they read.\n\nNot committed in the project's folder") && strstr(s, "to be finished here. That one worked in the project's own folder; you are in a worktree") && !strstr(s, "worked on it before you") &&
          strstr(s, "(that conversation's doing, or another's):\n\n- a b.c\n- new/\n- (and 3 more)\n\n") && strstr(s, "of that conversation the first and the last:\n\n") && strstr(s, "> 按钮再大一点\n") && !strstr(s, "It is done when") && strstr(s, "ycode commits them to this worktree's branch"));
    const char *last = strstr(s, "\n## What was said and done in the conversation before\n\nWHAT WAS SAID\n");
    CHECK(last && !strcmp(strstr(last, "SAID\n"), "SAID\n\nThat is how far it had come. What comes next is said at the top of this message: one of the two, by what they said here.\n"));
    free(s);
    w->flags |= YC_WORKF_GOAHEAD;
    s = yc_work_order(w, &(yc_order){ .git = true, .theirs = true, .was = 70, .told = "WHAT WAS SAID\n" });
    CHECK((last = strstr(s, "WHAT WAS SAID\n")) && !strcmp(last, "WHAT WAS SAID\n\nThat is how far it had come. What comes next is said at the top of this message.\n") && !strstr(s, "depends on"));
    free(s);
    s = yc_work_order(w, &(yc_order){ .git = true, .theirs = true, .was = 70, .here = true });
    w->flags &= ~(unsigned)YC_WORKF_GOAHEAD;
    CHECK(strstr(s, "to be finished here. They have said since that it is to be done now") && !strstr(s, "What comes next depends") && strstr(s, "Its commits and changes are in this folder") && !strstr(s, "own folder") && !strstr(s, "Not committed") && !strstr(s, "end of this message"));
    free(s);
    s = yc_work_order(w, &(yc_order){ .git = true, .theirs = true, .was = 70, .gone = "ycode/login" });
    CHECK(strstr(s, "The folder it worked in is gone; what it committed may still be on the branch ycode/login.") && !strstr(s, "own folder"));
    free(s);
    s = yc_work_order(w, &(yc_order){ .git = true, .theirs = true });
    CHECK(strstr(s, "which is deleted") && strstr(s, "to be finished here.\n\nWhat comes next depends on what they said there:") && !strstr(s, "read_thread") && !strstr(s, "own folder") && strstr(s, "> 把登录页改成新样子\n"));
    free(s);
    yc_lead_free(l);
}

/* what git says of an item's files, and any bytes as text */
static int seven(void *u, const char *path) { ++*(int *)u; return strlen(path) > 1 ? 7 : 0; }
static void files(void) {
#define GIT(s) s, sizeof s - 1
    int n, asked = 0;
    char *s = yc_work_files(GIT("12\t3\tsrc/a b.c\0-\t-\tlogo.png\0"), GIT("new file.txt\0b\0"), seven, &asked, &n);
    CHECK(s && !strcmp(s, "src/a b.c +12 -3\nlogo.png +0 -0\nnew file.txt +7 -0\nb +0 -0") && n == 4 && asked == 2);
    free(s);
    s = yc_work_files(GIT("1\t0\ta\nb\tc\0nothing of git's\0" "2\t1\t\xff.txt\0"), NULL, 0, NULL, NULL, &n);   /* (a path is a line, whatever is in it) */
    CHECK(s && !strcmp(s, "a b c +1 -0\n?.txt +2 -1") && n == 2);
    free(s);
    s = yc_work_files(GIT("1\t0\twhole\0" "1\t0\tcut-of"), GIT("too\0to"), NULL, NULL, &n);
    CHECK(s && !strcmp(s, "whole +1 -0\ntoo +0 -0") && n == 2);
    free(s);
    CHECK(!yc_work_files(NULL, 0, NULL, 0, NULL, NULL, &n) && !n && !yc_work_files(GIT("\0\0"), GIT("\0"), NULL, NULL, &n) && !n);
    yb_buf many = { 0 };
    for (int i = 0; i < YC_WORK_FILES + 50; i++) { char one[40]; snprintf(one, sizeof one, "1\t1\tf%d", i); yb_buf_append(&many, one, strlen(one) + 1); }
    s = yc_work_files(many.p, many.len, GIT("last\0"), seven, &asked, &n);
    int lines = 1;
    for (const char *p = s; (p = strchr(p, '\n')); p++) lines++;
    CHECK(lines == YC_WORK_FILES && n == YC_WORK_FILES + 51 && !strstr(s, "last") && asked == 2);   /* (counted, and nobody asked how long it is) */
    free(s);
    yb_buf_free(&many);
    static char longs[3 * 4096 + 40];   /* names of 4 KB: as many as there is room for, the others counted */
    size_t at = 0;
    for (int i = 0; i < 3; i++) { memcpy(longs + at, "1\t1\t", 4); memset(longs + at + 4, 'x', 4090); at += 4095; }
    s = yc_work_files(longs, at, longs, at, NULL, NULL, &n);
    CHECK(s && strlen(s) <= YC_WORK_FILES_MAX && n == 6);
    free(s);

    /* what a conversation leaves uncommitted: what its agent wrote, what else changed while it was at work; the others are not its. A folder
     * that is a repository of its own is named whole */
    yc_unsaved u;
    yc_work_unsaved(GIT("mine.c\0both.c\0theirs.c\0new/\0sub\0a\0ab\0other\0"), GIT("both.c\0new/a.c\0gone.c\0mine.c\0a-b\0a!c\0a/c\0a0\0ab.c/x\0"), GIT("theirs.c\0both.c\0sub/x\0abc/d\0"), &u);
    CHECK(u.nits == 4 && u.its && !strcmp(u.its, "mine.c\nboth.c\nnew/\na") && u.nmaybe == 2 && u.maybe && !strcmp(u.maybe, "theirs.c\nsub"));
    free(u.its); free(u.maybe);
    yc_work_unsaved(GIT("a\nb\0\0cut"), GIT("a\nb\0cut"), GIT("cut"), &u);   /* (a path is a line; half of one is none) */
    CHECK(u.nits == 1 && u.its && !strcmp(u.its, "a b") && !u.nmaybe && !u.maybe);
    free(u.its);
    yc_work_unsaved(NULL, 0, GIT("a\0"), GIT("a\0"), &u);
    CHECK(!u.its && !u.maybe && !u.nits && !u.nmaybe);
    yb_buf lot = { 0 };
    for (int i = 0; i < 2 * YC_LEAD_UNSAVED; i++) { char one[40]; snprintf(one, sizeof one, "f%d", i); yb_buf_append(&lot, one, strlen(one) + 1); }
    yc_work_unsaved(lot.p, lot.len, NULL, 0, lot.p, lot.len, &u);
    lines = 1;
    for (const char *p = u.maybe; p && (p = strchr(p, '\n')); p++) lines++;
    CHECK(!u.its && lines == YC_LEAD_UNSAVED && u.nmaybe == 2 * YC_LEAD_UNSAVED);
    free(u.maybe);
    yb_buf_free(&lot);

    /* the change itself, for the one who judges it: whole files, between fences longer than any in it; the others named, with how to see them */
#define PART(name, body) "diff --git a/" name " b/" name "\nindex 1..2 100644\n--- a/" name "\n+++ b/" name "\n@@ -1 +1 @@\n" body
#define A_B "0123456789abcdef", "fedcba9876543210"
    s = yc_work_change(GIT(PART("a b.c", "-one\n+two\n") PART("c.md", " ```\n+diff --git a/x b/x\n")), false, A_B);
    CHECK(s && !strcmp(s, "Its change:\n\n````diff\n" PART("a b.c", "-one\n+two\n") PART("c.md", " ```\n+diff --git a/x b/x\n") "````"));
    free(s);
    yb_buf big = { 0 };
    yb_buf_puts(&big, PART("a.c", "+a\n") PART("lock.json", ""));
    while (big.len < YC_LEAD_DIFF) yb_buf_puts(&big, "+\xe5\xad\x97 0123456789\n");
    const size_t two = big.len;
    yb_buf_puts(&big, PART("z.c", "+z\n"));
    s = yc_work_change(big.p, big.len, false, A_B);
    CHECK(s && !strcmp(s, "Its change:\n\n```diff\n" PART("a.c", "+a\n") PART("z.c", "+z\n") "```\n\nToo long for here: lock.json. Read it in its worktree before you judge it (git diff 0123456789 fedcba9876)."));
    free(s);
    s = yc_work_change(big.p, two, true, A_B);   /* (cut: the last one there is not whole, however short; others may come after it) */
    CHECK(s && strstr(s, "+a\n```\n\nToo long for here: lock.json and more. Read them in"));
    free(s);
    const size_t first = sizeof PART("a.c", "+a\n") - 1;
    s = yc_work_change(big.p + first, two - first, false, A_B);
    CHECK(s && !strcmp(s, "Its change is too long for here: read it in its worktree before you judge it (git diff 0123456789 fedcba9876)."));
    free(s);
    s = yc_work_change(GIT(PART("a.c", "+a\n")), true, A_B);
    CHECK(s && !strncmp(s, "Its change is too long for here", 31));
    free(s);
    big.len = 0;
    for (int i = 0; i < 40; i++) {   /* many: some there, some named, the rest counted; bytes that are no text, one that ends a text */
        char head[80];
        snprintf(head, sizeof head, "diff --git \"a/f\\303%02d\" \"b/f\\303%02d\"\n+", i, i);
        yb_buf_puts(&big, head);
        for (int k = 0; k < 990; k++) yb_buf_append(&big, k == 500 ? "\0" : "\xff", 1);
        yb_buf_puts(&big, "\n");
    }
    s = yc_work_change(big.p, big.len, false, A_B);
    CHECK(s && strlen(s) <= YC_LEAD_DIFF && yb_utf8_valid(s, strlen(s)) && strstr(s, "\"b/f\\30300\"\n+???") && strstr(s, "Too long for here: f\\303") && strstr(s, " more. Read them in"));
    free(s);
    yb_buf_free(&big);
    CHECK(!yc_work_change(NULL, 0, false, A_B) && !yc_work_change("", 0, false, A_B));

    s = yc_lead_clean(GIT("a\xff" "b\0cd"), 100);
    CHECK(s && !strcmp(s, "a?b"));
    free(s);
    s = yc_lead_clean(GIT("a\xc3\xa9"), 3);
    CHECK(s && !strcmp(s, "a\xc3\xa9"));
    free(s);
    s = yc_lead_clean(GIT("a\xc3\xa9"), 2);   /* (not in the middle of a character) */
    CHECK(s && !strcmp(s, "a"));
    free(s);
    CHECK(!yc_lead_clean(NULL, 0, 10) && !yc_lead_clean("", 0, 10) && !yc_lead_clean(GIT("\0a"), 10));
#undef GIT
}

/* ---- a made-up world ---- */

/* a CHECK that is counted only when it fails: there are millions of them */
#define HOLDS(cond) do { if (!(cond)) { unit_checks++; unit_failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static unsigned seed;
static unsigned pick(unsigned n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }   /* the same each time it is run */
static bool odds(unsigned in_100) { return pick(100) < in_100; }

typedef struct { bool there, busy; } talk;   /* a conversation: not deleted, a turn of its runs */
typedef struct {
    yc_lead *l;
    int64_t last;                            /* the ids given out */
    talk *t;                                 /* by thread */
    int64_t nt, ct;
    bool agreed;                             /* to the repository's setup */
    int over[YC_WORK_STATES], started, calls, refusals, handed, told, urged, nudged, silent, waited, began, stopped, broke;
    bool they;                               /* this step is the person's doing, or answers them */
    bool lands;                              /* the list merges by itself */
    int landed, caught, held;                /* merged by the program, the main branch brought in first, how many of those held */
    bool bad;                                /* nothing can be done these days: no network, no quota */
} world;

static talk *of(world *x, const yc_work *w) { return w->thread ? &x->t[w->thread] : NULL; }
static void speak(world *x, yc_work *w) { if (yc_work_on(x->l, w, YC_WE_TURN)) of(x, w)->busy = true; }   /* a message to the one that does it */

static int64_t talk_new(world *x, bool busy) {
    if (x->nt == x->ct) x->t = yb_realloc(x->t, (size_t)(x->ct *= 2) * sizeof *x->t);
    x->t[x->nt] = (talk){ true, busy };
    return x->nt++;
}

/* the person hands one of their conversations over, at work or not: it goes on with it, or another takes over from it */
static void hand(world *x) {
    const int64_t thread = talk_new(x, odds(40));
    const bool stays = odds(50);
    yc_work *w = yc_lead_hand(x->l, ++x->last, thread, stays);
    HOLDS(w != NULL);
    if (!w) return;
    w->project = 1;
    yc_work_name(w, "handed over");
    HOLDS(stays ? w->state == YC_WORK_DOING && w->thread == thread : w->state == YC_WORK_QUEUED && w->was == thread && !w->thread);
    x->handed++;
    if (odds(75)) return;
    if (stays) HOLDS(yc_work_on(x->l, w, YC_WE_WAIT));   /* they had told it to wait, and that is so still */
    HOLDS(yc_work_on(x->l, w, YC_WE_LATER));
}

/* the person has one go on that they had told to wait: it is told so, unless it does not know yet what it does */
static bool begin(world *x, yc_work *w) {
    const bool waited = w->flags & YC_WORKF_WAITS;
    if (!yc_work_on(x->l, w, YC_WE_READY)) return false;
    if (waited) { x->began++; if (!(w->flags & YC_WORKF_TELL)) speak(x, w); }
    return true;
}

/* the program: one handed over is told what it does, at its next rest -- not at once: what it takes over is read first */
static void tells_owner(world *x, yc_work *w) {
    speak(x, w);
    HOLDS(yc_work_on(x->l, w, YC_WE_TOLD));
    x->told++;
}

/* ... what the rule calls "now" is started, and nothing else ever is */
static void push(world *x) {
    for (int i = 0; i < x->l->nworks; i++) {
        yc_work *w = x->l->works[i];
        if ((w->flags & YC_WORKF_TELL) && w->state == YC_WORK_DOING && !w->making && !(w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT)) && !w->until && !of(x, w)->busy && odds(50)) tells_owner(x, w);
    }
    for (int i = 0; x->lands && !yc_lead_paused(x->l) && i < x->l->nworks; i++) if (yc_work_waits(x->l, x->l->works[i]).why == YC_WAIT_MERGE) HOLDS(yc_work_on(x->l, x->l->works[i], YC_WE_LAND));
    for (yc_work *w; (w = yc_lead_next(x->l));) {
        const yc_lead *l = x->l;
        HOLDS(yc_lead_running(l) < l->together && !w->nafter && !w->gone && w->source != YC_WORK_ADDED && !(w->flags & YC_WORKF_LATER));
        HOLDS((l->thread && l->mode == YC_LEAD_AUTO && !l->paused && l->nstuck < YC_LEAD_ROW) || (w->flags & YC_WORKF_GO));   /* stopped, or by hand: only what was told to */
        HOLDS(yc_work_on(x->l, w, YC_WE_OPEN));
        x->started++;
    }
}

static void made(world *x, yc_work *w) {   /* its worktree is there, or is not */
    if (!x->agreed && odds(50)) { w->command = yb_strdup("make setup"); HOLDS(yc_work_on(x->l, w, YC_WE_HELD)); return; }
    if (odds(10)) { yb_replace(&w->report, "no room"); HOLDS(yc_work_on(x->l, w, YC_WE_FAIL)); return; }
    w->thread = talk_new(x, false);
    HOLDS(yc_work_on(x->l, w, YC_WE_OPENED));
    if (!(w->flags & YC_WORKF_TELL)) speak(x, w);
}

/* an item's number: mostly one in such a state (bits), else any, else one that may not be there */
static long long some(const world *x, unsigned states) {
    const yc_lead *l = x->l;
    if (!l->nworks || odds(3)) return pick(200);
    if (odds(85)) for (int i = (int)pick((unsigned)l->nworks), k = 0; k < l->nworks; k++, i = (i + 1) % l->nworks) if (states & 1u << l->works[i]->state) return l->works[i]->id;
    return l->works[pick((unsigned)l->nworks)]->id;
}

/* what an agent asks of the list, some of it nonsense: refused, or all of it done */
static void agent_call(world *x) {
    yb_buf b = { 0 };
    char one[256];
    const unsigned next = 1u << YC_WORK_IDEA | 1u << YC_WORK_QUEUED, all = (1u << YC_WORK_MERGED) - 1, stuck = 1u << YC_WORK_STUCK, back = 1u << YC_WORK_BACK;
    yb_buf_puts(&b, "{\"add\":[");
    int add = odds(x->l->nworks < 12 ? 40 : x->l->nworks < 30 ? 10 : 1) ? 1 + (int)pick(3) : 0;   /* (a list of the size people have, now and then a long one) */
    for (int i = 0; i < add; i++) {
        snprintf(one, sizeof one, "%s{\"ref\":\"r%d\",\"title\":\"t\",\"done\":\"d\"%s", i ? "," : "", i, odds(70) ? ",\"said\":\"these are my words\"" : odds(50) ? ",\"said\":\"not mine\"" : "");
        yb_buf_puts(&b, one);
        if (odds(30)) { snprintf(one, sizeof one, ",\"after\":[%lld%s]", some(x, all), i && odds(50) ? ",\"r0\"" : ""); yb_buf_puts(&b, one); }
        if (odds(40)) { snprintf(one, sizeof one, ",\"touches\":[\"d%u\"]", pick(4)); yb_buf_puts(&b, one); }
        if (odds(20)) yb_buf_puts(&b, ",\"look\":true");
        if (odds(10)) yb_buf_puts(&b, odds(70) ? ",\"later\":true" : ",\"later\":false");
        yb_buf_puts(&b, "}");
    }
    yb_buf_puts(&b, "],\"change\":[");
    if (odds(5)) {   /* one that passed does not hold after all */
        snprintf(one, sizeof one, "],\"judge\":[{\"id\":%lld,\"verdict\":\"return\",\"wrong\":\"red\"}]}", some(x, 1u << YC_WORK_DONE));
        yb_buf_puts(&b, one);
        goto said;
    }
    if (odds(8)) {   /* more is said of one that is finished */
        snprintf(one, sizeof one, "{\"id\":%lld,\"said\":\"these are my words\"}],\"judge\":[", some(x, 1u << YC_WORK_DONE));
        yb_buf_puts(&b, one);
        yb_buf_puts(&b, "]}");
        goto said;
    }
    const int what = (int)pick(6);   /* (one thing in most calls: with many in each, one of them is nearly always refused) */
    if (what == 0 || odds(5)) {
        snprintf(one, sizeof one, "{\"id\":%lld,\"brief\":\"b\"", some(x, odds(70) ? next : stuck));
        yb_buf_puts(&b, one);
        if (odds(20)) { snprintf(one, sizeof one, ",\"after\":[%lld]", some(x, all)); yb_buf_puts(&b, one); }
        else if (odds(20)) yb_buf_puts(&b, ",\"after\":[]");
        if (odds(20)) yb_buf_puts(&b, ",\"who\":\"cheap\"");
        if (odds(20)) { snprintf(one, sizeof one, ",\"place\":%u", 1 + pick(5)); yb_buf_puts(&b, one); }
        if (odds(20)) yb_buf_puts(&b, ",\"said\":\"these are my words\"");
        if (odds(10)) yb_buf_puts(&b, odds(50) ? ",\"later\":true" : ",\"later\":false");
        yb_buf_puts(&b, "}");
    }
    yb_buf_puts(&b, "],\"judge\":[");
    if (what == 1 || what == 2 || odds(5)) {
        const bool pass = odds(65);
        snprintf(one, sizeof one, "{\"id\":%lld,\"verdict\":\"%s\",\"wrong\":\"w\"}", some(x, pass ? back : back | stuck), pass ? "pass" : "return");
        yb_buf_puts(&b, one);
    }
    yb_buf_puts(&b, "],\"start\":[");
    if (what == 3 || what == 4 || odds(5)) { snprintf(one, sizeof one, "%lld%s", some(x, odds(80) ? 1u << YC_WORK_QUEUED : stuck), add && odds(40) ? ",\"r0\"" : ""); yb_buf_puts(&b, one); }
    yb_buf_puts(&b, "],\"drop\":[");
    if (odds(5)) { snprintf(one, sizeof one, "{\"id\":%lld,\"why\":\"w\"}", some(x, next)); yb_buf_puts(&b, one); }
    static const char *const how[] = { "stop", "go", "hand", "auto" };
    yb_buf_puts(&b, "]");
    if (odds(3)) { snprintf(one, sizeof one, ",\"run\":\"%s\"", how[pick(4)]); yb_buf_puts(&b, one); }
    yb_buf_puts(&b, "}");
said:;
    char *json = yb_buf_take(&b);
    person p = { "These are my words." };
    const bool spoke = odds(60);
    const yc_change_ask ask = { .lead = x->l, .person_spoke = spoke, .person = odds(25), .u = &p, .over = ask_over, .said = ask_said, .where = ask_where, .who = ask_who };
    x->they = spoke || ask.person;
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    yc_changes c;
    yb_buf no = { 0 };
    HOLDS(d != NULL);
    x->calls++;
    if (!yc_changes_read(yyjson_doc_get_root(d), &ask, &c, &no)) { x->refusals++; yb_buf_free(&no); yyjson_doc_free(d); free(json); return; }
    int was[YC_WORK_CHANGES];
    for (int i = 0; i < c.n; i++) { const yc_work *w = yc_lead_work(x->l, c.c[i].id); was[i] = w ? w->state : -1; }
    yc_changes_do(x->l, &c, &x->last, 5);
    for (int i = 0; i < c.n; i++) {   /* what was not refused has been done, all of it; and what follows from it */
        const yc_change *k = &c.c[i];
        yc_work *w = yc_lead_work(x->l, k->id);
        HOLDS(w != NULL);
        if (!w) continue;
        switch (k->kind) {
        case YC_WC_ADD: HOLDS(w->state == YC_WORK_QUEUED ? w->source != YC_WORK_ADDED : (w->state == YC_WORK_IDEA && !k->found) || w->state == YC_WORK_DROPPED); break;   /* (the person's own can be started at once) */
        case YC_WC_CHANGE:
            HOLDS(!(k->has & YC_WH_WHO) || w->state == YC_WORK_QUEUED || w->state == YC_WORK_IDEA);
            if (was[i] != YC_WORK_DONE) break;
            HOLDS(w->thread ? w->state == YC_WORK_DOING && w->again == 1 : w->state == YC_WORK_QUEUED);   /* they said more of one that is finished */
            w->again = 0;
            if (w->thread) speak(x, w);
            break;
        case YC_WC_JUDGE:
            HOLDS(k->pass ? w->state == YC_WORK_DONE || w->state == YC_WORK_MERGED : was[i] != YC_WORK_DOING && (k->another || !w->thread ? w->state == YC_WORK_QUEUED && !w->thread : w->state == YC_WORK_DOING));
            HOLDS(k->pass || w->thread || k->another || was[i] == YC_WORK_DONE);
            w->again = 0;
            if (!k->pass && w->thread) speak(x, w);
            break;
        case YC_WC_START:
            HOLDS((w->state == YC_WORK_QUEUED && (w->flags & YC_WORKF_GO)) || (w->state == YC_WORK_DOING && (w->flags & YC_WORKF_GOAHEAD)));
            if (w->state == YC_WORK_DOING && !(w->flags & YC_WORKF_TELL)) speak(x, w);
            break;
        case YC_WC_DROP:
            HOLDS(w->state == YC_WORK_DROPPED);
            if (of(x, w)) of(x, w)->busy = false;
            break;
        }
    }
    yc_changes_free(&c);
    yyjson_doc_free(d);
    free(json);
}

/* what the person does to one of them */
static void click(world *x, yc_work *w) {
    talk *t = of(x, w);
    switch (pick(15)) {
    case 13: case 14: { yc_work *done = yc_lead_work(x->l, some(x, 1u << YC_WORK_DONE)); if (done) yc_work_on(x->l, done, YC_WE_LAND); break; }
    case 0: yc_work_on(x->l, w, YC_WE_YES); break;
    case 1: case 2: yc_work_on(x->l, w, YC_WE_GO); break;
    case 3: if (odds(50)) yc_work_on(x->l, w, YC_WE_LATER); else begin(x, w); break;
    case 4: if (odds(30)) { if (t) t->busy = false; HOLDS(yc_work_on(x->l, w, YC_WE_DROP)); } break;
    case 5: if (t && t->busy && yc_work_on(x->l, w, YC_WE_HALT)) t->busy = false; break;
    case 6: yc_work_on(x->l, w, YC_WE_TAKE); break;
    case 7: if (t) yc_work_on(x->l, w, t->busy ? YC_WE_GIVE_BUSY : YC_WE_GIVE); break;
    case 8: if (t && t->there) { speak(x, w); yc_work_on(x->l, w, YC_WE_UNLAND); } break;   /* says something to its conversation, into its turn where one runs */
    case 9: yc_work_on(x->l, w, YC_WE_LOOKED); break;
    case 10: if (!t || !t->busy) yc_work_on(x->l, w, YC_WE_MERGED); break;
    case 11: if (odds(10) && t && !t->busy) { t->there = false; if (w->state == YC_WORK_DOING) yb_replace(&w->report, "deleted"); yc_work_on(x->l, w, YC_WE_LOST); } break;
    case 12: if (!w->thread) yc_work_on(x->l, w, YC_WE_AGAIN); break;   /* it is back, or passed, and who did it is not there: to another */
    }
}

/* it is its turn to be merged: it is in; the main branch had moved; or it could not be */
static void lands(world *x, yc_work *w) {
    talk *t = of(x, w);
    const unsigned k = pick(10);
    if (k < 5) { HOLDS(yc_work_on(x->l, w, YC_WE_MERGED)); x->landed++; }
    else if (k < 8 && t) { HOLDS(yc_work_on(x->l, w, YC_WE_CATCH)); x->caught++; speak(x, w); }
    else if (k < 8) HOLDS(yc_work_on(x->l, w, YC_WE_AGAIN));   /* nobody to be asked: another one takes over */
    else { w->land = 1 + (int)pick(YC_LAND_FAILED); if (w->land != YC_LAND_BUSY) yb_replace(&w->unmerged, "why"); }
}

/* what happens to its conversation */
static void happens(world *x, yc_work *w) {
    if (w->making) { made(x, w); return; }
    talk *t = of(x, w);
    if (w->state == YC_WORK_DONE && (w->flags & YC_WORKF_LAND) && odds(60)) {
        if (w->land == YC_LAND_BUSY) w->land = 0;
        if (yc_work_waits(x->l, w).why == YC_WAIT_LAND) lands(x, w);
        return;
    }
    const bool halted = w->flags & YC_WORKF_HALT;
    if (!t || !t->busy) {
        if (t && halted && odds(20)) t->busy = true;   /* a report of one it had sent out wakes it: it waits for the person still */
        else if (w->until && odds(50)) speak(x, w);    /* its limit reset */
        else if (odds(15)) {   /* the main conversation has been at rest for long; now and then it reads nothing at all */
            if (odds(90) && yc_work_on(x->l, w, YC_WE_NUDGE)) x->nudged++;
            else if (yc_work_on(x->l, w, YC_WE_SILENT)) x->silent++;
        }
        return;
    }
    switch (x->bad ? 2 : pick(10)) {
    case 0: w->permit = true; break;
    case 1: if (w->permit) w->permit = false; break;
    case 2: t->busy = false; yb_replace(&w->report, "an error"); w->permit = false; yc_work_on(x->l, w, YC_WE_FAIL); break;
    case 3: if (!(w->flags & YC_WORKF_TAKEN)) { t->busy = false; w->permit = false; w->until = halted ? 0 : 9; } break;   /* (one that waits for the person does not go on when that resets) */
    default:
        if (w->permit) break;   /* (it waits for the answer) */
        t->busy = false;
        yb_replace(&w->report, "did it");
        if (w->source == YC_WORK_HANDED && !(w->flags & YC_WORKF_GOAHEAD) && odds(40) && yc_work_on(x->l, w, YC_WE_WAIT)) { x->waited++; break; }   /* it says that it is to wait for the person */
        const bool loose = odds(25);   /* files changed, nothing committed */
        if (loose && yc_work_on(x->l, w, YC_WE_URGE)) { x->urged++; speak(x, w); break; }
        if (!loose && odds(70) && yc_work_on(x->l, w, YC_WE_HOLDS)) { x->held++; break; }
        if (odds(20) && !loose) w->flags |= YC_WORKF_EMPTY;
        if (yc_work_on(x->l, w, YC_WE_END) && loose) w->flags |= YC_WORKF_LOOSE;
    }
}

static void restart(world *x) {   /* the app went, and is there again: nothing runs; push.c goes on with what was cut off */
    for (int i = 0; i < x->l->nworks; i++) {
        yc_work *w = x->l->works[i];
        talk *t = of(x, w);
        const bool cut = t && t->busy;
        w->permit = false;
        w->until = 0;
        if (t) t->busy = false;
        if (w->state != YC_WORK_DOING) continue;
        if (w->making) HOLDS(yc_work_on(x->l, w, YC_WE_REDO));
        else if (w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT)) continue;
        else if (cut) speak(x, w);
        else yc_work_on(x->l, w, YC_WE_END);
    }
}

/* each unfinished one says whom it waits for, and that is so */
static void truth(world *x, long step) {
    const yc_lead *l = x->l;
    int doing = 0, before = unit_failures;
    for (int i = 0; i < l->nworks; i++) {
        const yc_work *w = l->works[i];
        const talk *t = w->thread ? &x->t[w->thread] : NULL;
        const yc_wait q = yc_work_waits(l, w);
        HOLDS(!yc_work_over(w->state) && q.whom > YC_FOR_NOBODY && q.why > YC_WAIT_NOTHING && q.why < YC_WAITS);
        HOLDS(q.whom != YC_FOR_LEAD || l->thread);
        HOLDS(q.why != YC_WAIT_WORK || (t && t->there && (t->busy || (w->flags & YC_WORKF_TELL))));   /* said to be done: somebody does it, or is about to be told */
        HOLDS(!(w->flags & YC_WORKF_TELL) || (w->source == YC_WORK_HANDED && w->state != YC_WORK_IDEA && w->state != YC_WORK_CHECK && w->state != YC_WORK_BACK && w->state != YC_WORK_DONE));   /* (none comes back that nobody was told of) */
        HOLDS(!(w->flags & YC_WORKF_TELL) || w->thread || w->was);           /* ... and it is known where it began */
        HOLDS(!(w->flags & YC_WORKF_CATCH) || (w->state == YC_WORK_DOING && !w->making && w->thread && (w->flags & YC_WORKF_LAND)));
        HOLDS(!(w->flags & YC_WORKF_LAND) || !(w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT)));   /* what they took to themselves is not merged behind their back */
        HOLDS(!w->land || (w->state == YC_WORK_DONE && (w->flags & YC_WORKF_LAND)));
        HOLDS(q.why != YC_WAIT_CATCH || t->busy);
        HOLDS(q.why != YC_WAIT_TREE || w->making);
        HOLDS(q.why != YC_WAIT_NOW);                                         /* push has been through */
        HOLDS(q.why != YC_WAIT_STUCK || w->report);
        HOLDS(!(t && t->busy) || w->state == YC_WORK_DOING);                 /* nobody works on one that is not being done */
        HOLDS(!w->thread || t->there);
        HOLDS(!(w->flags & YC_WORKF_LOOSE) || (w->state != YC_WORK_DONE && w->state != YC_WORK_QUEUED));   /* what could not be merged is not said to be ready for it */
        HOLDS(!(w->flags & YC_WORKF_URGED) || w->state == YC_WORK_DOING);
        const bool put_off = w->flags & YC_WORKF_LATER, told_wait = w->flags & YC_WORKF_WAITS, halt = w->flags & YC_WORKF_HALT, theirs = w->flags & YC_WORKF_TAKEN;
        HOLDS(!told_wait || (w->state == YC_WORK_DOING && w->source == YC_WORK_HANDED && !w->making && halt != theirs));
        HOLDS(!put_off || w->state == YC_WORK_QUEUED || told_wait);
        HOLDS(!(w->flags & YC_WORKF_GOAHEAD) || w->source == YC_WORK_HANDED);
        HOLDS((q.why == YC_WAIT_HELD) == (told_wait && !theirs && !put_off && !w->permit));
        HOLDS(!(w->flags & (YC_WORKF_NUDGED | YC_WORKF_SILENT)) || w->state == YC_WORK_BACK || w->state == YC_WORK_STUCK || w->gone);   /* only what is to be decided is left lying */
        HOLDS(!(w->flags & YC_WORKF_SILENT) || (q.whom != YC_FOR_LEAD && !(w->flags & YC_WORKF_NUDGED)));
        if (q.why == YC_WAIT_ROOM) HOLDS(yc_lead_running(l) >= l->together);
        if (q.why == YC_WAIT_PILE) { int back = 0; for (int k = 0; k < l->nworks; k++) back += l->works[k]->state == YC_WORK_BACK; HOLDS(back >= YC_WORK_PILE && back >= yc_lead_together(l)); }
        /* what it waits for is there, and following it comes to somebody */
        const yc_work *at = w;
        for (int hops = 0; at; hops++) {
            const yc_wait r = yc_work_waits(l, at);
            if (r.whom != YC_FOR_ITEM || !r.item) break;
            at = yc_lead_work(l, r.item);
            HOLDS(at != NULL && hops < l->nworks);
            if (hops >= l->nworks) break;
        }
        for (int k = 0; k < w->nafter; k++) HOLDS(yc_lead_work(l, w->after[k]));
        HOLDS(i == 0 || w->place > l->works[i - 1]->place);
        doing += (w->state == YC_WORK_DOING) && !w->permit && !(w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT));
    }
    HOLDS(doing == yc_lead_running(l));
    /* the list is not done, nobody is at it, and nobody told the person: that is not to be. (By hand, stopped, put off by them: they know) */
    bool stands = false, off = false;
    for (int i = 0; i < l->nworks; i++) {
        const yc_work *w = l->works[i];
        const yc_wait q = yc_work_waits(l, w);
        stands |= w->state == YC_WORK_QUEUED && !(w->flags & YC_WORKF_LATER);
        off |= (w->flags & YC_WORKF_LATER) != 0;
        HOLDS((q.why == YC_WAIT_PAUSE) == (l->thread && l->mode == YC_LEAD_AUTO && (l->paused || l->nstuck == YC_LEAD_ROW) && w->state == YC_WORK_QUEUED && !(w->flags & (YC_WORKF_LATER | YC_WORKF_GO)) && !w->gone && !w->nafter));
    }
    HOLDS(l->nstuck >= 0 && l->nstuck <= YC_LEAD_ROW && !(l->paused && l->mode == YC_LEAD_HAND) && !(l->nstuck && l->mode == YC_LEAD_HAND));
    HOLDS(!stands || off || !yc_lead_rests(l) || (yc_lead_by_hand(l) && yc_lead_paused(l) != YC_LEAD_BROKEN) || yc_lead_for_person(l));
    HOLDS(yc_lead_asked(l) <= yc_lead_for_person(l));
    if (unit_failures > before) {
        printf("  at step %ld: mode %d, paused %d, %d in a row held up\n", step, l->mode, l->paused, l->nstuck);
        for (int i = 0; i < l->nworks; i++) {
            const yc_work *w = l->works[i];
            const yc_wait q = yc_work_waits(l, w);
            printf("    #%lld state %d flags %u making %d thread %lld busy %d: whom %d why %d item %lld\n", (long long)w->id, w->state, w->flags, w->making, (long long)w->thread, w->thread ? x->t[w->thread].busy : -1, q.whom, q.why, (long long)q.item);
        }
    }
}

static void sweep(world *x) {
    for (int i = 0; i < x->l->nworks; i++) if (yc_work_over(x->l->works[i]->state)) x->over[x->l->works[i]->state]++;
    yc_lead_sweep(x->l);
}

/* everyone does their part: whatever state it was left in, the list is done to the end */
static void to_the_end(world *x) {
    for (int turn = 0; turn < 3000 && x->l->nworks; turn++) {
        for (int i = 0; i < x->l->nworks; i++) {
            yc_work *w = x->l->works[i];
            talk *t = of(x, w);
            const yc_wait q = yc_work_waits(x->l, w);
            switch (q.why) {
            case YC_WAIT_YES: case YC_WAIT_START: HOLDS(yc_work_on(x->l, w, YC_WE_GO)); break;
            case YC_WAIT_PAUSE: HOLDS(yc_lead_pause(x->l, false)); break;
            case YC_WAIT_LATER: HOLDS(yc_work_on(x->l, w, YC_WE_GO) || begin(x, w)); break;
            case YC_WAIT_HELD: HOLDS(begin(x, w)); break;
            case YC_WAIT_TAKEN: HOLDS(yc_work_on(x->l, w, t->busy ? YC_WE_GIVE_BUSY : YC_WE_GIVE)); break;
            case YC_WAIT_PERMIT: w->permit = false; break;
            case YC_WAIT_STOPPED: case YC_WAIT_LIMIT: speak(x, w); break;
            case YC_WAIT_GONE: { char one[64]; snprintf(one, sizeof one, "{\"change\":[{\"id\":%lld,\"after\":[]}]}", (long long)w->id); HOLDS(taken(x->l, one, NULL, false, &x->last)); break; }
            case YC_WAIT_COMMAND: x->agreed = true; for (int k = 0; k < x->l->nworks; k++) yb_replace(&x->l->works[k]->command, NULL); break;
            case YC_WAIT_JUDGE:
                if (!(w->flags & YC_WORKF_LOOSE)) HOLDS(yc_work_on(x->l, w, YC_WE_PASS));
                else if (t) { HOLDS(yc_work_on(x->l, w, YC_WE_RETURN)); speak(x, w); }
                else HOLDS(yc_work_on(x->l, w, YC_WE_AGAIN));
                break;
            case YC_WAIT_STUCK: HOLDS(yc_work_on(x->l, w, YC_WE_AGAIN)); break;
            case YC_WAIT_LOOK: HOLDS(yc_work_on(x->l, w, YC_WE_LOOKED)); break;
            case YC_WAIT_MERGE: HOLDS(yc_work_on(x->l, w, YC_WE_MERGED)); break;
            case YC_WAIT_LAND: HOLDS(yc_work_on(x->l, w, YC_WE_MERGED)); break;
            case YC_WAIT_BUSY: w->land = 0; break;
            case YC_WAIT_UNMERGED: HOLDS(yc_work_on(x->l, w, YC_WE_LAND)); break;
            case YC_WAIT_CATCH: t->busy = false; HOLDS(yc_work_on(x->l, w, YC_WE_HOLDS)); break;
            case YC_WAIT_TREE: made(x, w); break;
            case YC_WAIT_WORK: if (w->flags & YC_WORKF_TELL) tells_owner(x, w); t->busy = false; HOLDS(yc_work_on(x->l, w, YC_WE_END)); break;
            default: break;   /* another item, the program */
            }
        }
        sweep(x);
        push(x);
    }
    CHECK(!x->l->nworks);
}

static int seldom[3];   /* of all the worlds: those that waited for the person's word, those that began by it, those that held with the main branch in them */
static void at_random(long steps_, int mode, int together, int64_t keeper) {
    world x = { .l = list_new(mode, keeper), .last = 1000, .nt = 1, .ct = 256, .lands = together == 3 };
    x.t = yb_calloc((size_t)x.ct, sizeof *x.t);
    x.l->together = together;
    const int before = unit_failures;
    for (long i = 0; i < steps_ && unit_failures < before + 20; i++) {
        yc_work *w = x.l->nworks ? x.l->works[pick((unsigned)x.l->nworks)] : NULL;
        const unsigned what = pick(100);
        int64_t stays[YC_WORKS_MAX];   /* those that only the person has go on */
        int nstays = 0;
        for (int k = 0; k < x.l->nworks; k++) if (x.l->works[k]->flags & (YC_WORKF_LATER | YC_WORKF_WAITS)) stays[nstays++] = x.l->works[k]->id;
        x.they = what >= 20 && what < 48;
        const bool broke = yc_lead_paused(x.l) == YC_LEAD_BROKEN;
        if (what < 20) agent_call(&x);
        else if (what < 45) { if (w) click(&x, w); }
        else if (what < 47) { if (x.l->nworks < 20) hand(&x); }
        else if (what < 48) {   /* they stop the list, have it go on, change what it goes by (back again soon: the numbers below are of the mode it began with) */
            if (x.l->mode != mode) yc_lead_go_by(x.l, mode);
            else if (odds(20)) yc_lead_go_by(x.l, mode == YC_LEAD_HAND ? YC_LEAD_AUTO : YC_LEAD_HAND);
            else if (yc_lead_pause(x.l, !yc_lead_paused(x.l))) x.stopped++;
        }
        else if (what < 97) { if (w) happens(&x, w); }
        else if (odds(10)) x.bad = !x.bad;
        else if (what < 98) { x.agreed = !x.agreed; for (int k = 0; k < x.l->nworks; k++) yb_replace(&x.l->works[k]->command, NULL); }   /* agreed to; or it changed */
        else restart(&x);
        sweep(&x);
        push(&x);
        truth(&x, i);
        x.broke += !broke && yc_lead_paused(x.l) == YC_LEAD_BROKEN;
        for (int k = 0; k < nstays && !x.they; k++) { const yc_work *s = yc_lead_work(x.l, stays[k]); HOLDS(s && (s->flags & (YC_WORKF_LATER | YC_WORKF_WAITS))); }
        if (i % 5000 == 4999) to_the_end(&x);
    }
    to_the_end(&x);
    CHECK(x.started > 0 && x.over[YC_WORK_MERGED] > 0 && x.over[YC_WORK_DROPPED] > 0 && x.refusals < x.calls && x.refusals > 0 && x.handed > 0 && x.told > 0 && x.urged > 0 && (x.nudged > 0) == (keeper > 0) && (x.silent > 0) == (keeper > 0) && x.stopped > 0);
    CHECK(x.landed > 0 && x.caught > 0);
    seldom[0] += x.waited;
    seldom[2] += x.held;
    seldom[1] += x.began;
    CHECK(keeper ? x.broke > 0 || mode != YC_LEAD_AUTO : !x.broke);   /* (one that is by hand is seldom long enough by itself for three in a row) */
    if (getenv("YCODE_LEAD_STEPS")) printf("  %ld steps, mode %d, %d at once: %d started, %d merged, %d dropped, %d of %d calls refused, %d handed over, %d told, %d urged, %d nudged, %d left to the person, %d waited for their word, %d began by it, stopped or begun again %d times by them, %d by itself; %d landed, %d times the main branch came first, %d held\n", steps_, mode, together, x.started, x.over[YC_WORK_MERGED], x.over[YC_WORK_DROPPED], x.refusals, x.calls, x.handed, x.told, x.urged, x.nudged, x.silent, x.waited, x.began, x.stopped, x.broke, x.landed, x.caught, x.held);
    yc_lead_free(x.l);
    free(x.t);
}

void test_lead(void) {
    words();
    to_wait();
    waiting();
    steps();
    going();
    asking();
    the_person();
    their_word();
    silence();
    committing();
    merging();
    bounds();
    moving();
    kept();
    plans();
    texts();
    files();
    const char *n = getenv("YCODE_LEAD_STEPS");   /* the rules changed: a million once */
    const long each = (n ? atol(n) : 100000) / 4;
    seed = getenv("YCODE_LEAD_SEED") ? (unsigned)atoi(getenv("YCODE_LEAD_SEED")) : 30;
    at_random(each, YC_LEAD_HAND, 1, 7);
    at_random(each, YC_LEAD_HAND, 3, 0);
    at_random(each, YC_LEAD_AUTO, 1, 7);
    at_random(each, YC_LEAD_AUTO, 3, 7);
    CHECK(seldom[0] > 0 && seldom[1] > 0 && seldom[2] > 0);
}
