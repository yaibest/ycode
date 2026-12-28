/* The database's migrations (core/store.c): schema 11's worktrees table made from the paths the threads named
 * (docs/design/worktree/model-create.md); the worktree rows' calls. */
#include "unit.h"
#include "core/store.h"
#include "core/lead/lead.h"
#include "proto/msg.h"
#include "base/util.h"
#include <sqlite3.h>
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <unistd.h>
#endif

typedef struct { int n; int64_t wt[8], id[8]; int state[8]; char want[8][64]; } seen;

static struct { int n; int64_t id[8]; int order[8]; char icon[8][16]; } projects_seen;   /* batch 14 D1 */
static void on_project(void *u, const yc_project_row *r) {
    (void)u;
    if (projects_seen.n == 8) return;
    projects_seen.id[projects_seen.n] = r->id;
    projects_seen.order[projects_seen.n] = r->sort_order;
    snprintf(projects_seen.icon[projects_seen.n], sizeof projects_seen.icon[0], "%s", r->icon ? r->icon : "(null)");
    projects_seen.n++;
}
static int seen_turn_of;
static int auto_of;
static void on_thread_seen(void *u, const yc_thread_row *r) { (void)u; if (r->id == 4) { seen_turn_of = r->seen_turn; auto_of = r->auto_approve; } }
static int64_t aside_project;
static int aside_threads;   /* threads loaded of aside_project */
static void on_thread_aside(void *u, const yc_thread_row *r) { (void)u; if (r->project == aside_project) aside_threads++; }
static void on_project_none(void *u, const yc_project_row *r) { (void)u; (void)r; }
static void on_thread(void *u, const yc_thread_row *r) {
    seen *s = u;
    if (s->n == 8) return;
    s->wt[s->n] = r->worktree_id;
    s->id[s->n] = r->id;
    s->state[s->n] = r->worktree_state;
    snprintf(s->want[s->n], sizeof s->want[0], "%s", r->want_config ? r->want_config : "");
    s->n++;
}

static void an_intro(void *u, int64_t project, const char *card) { (void)project; *(int *)u += !strcmp(card, "{\"WHAT\":{\"text\":\"two\"}}"); }

static int version_of(const char *path) {   /* PRAGMA user_version, read apart from the store */
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int v = -1;
    if (sqlite3_open(path, &db) == SQLITE_OK && sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    sqlite3_close(db);
    return v;
}

static void raw(const char *path, const char *sql) {
    sqlite3 *db = NULL;
    char *err = NULL;
    CHECK(sqlite3_open(path, &db) == SQLITE_OK);
    if (sqlite3_exec(db, sql, NULL, NULL, &err) != SQLITE_OK) { printf("  sql: %s\n", err ? err : "?"); unit_failures++; }
    sqlite3_free(err);
    sqlite3_close(db);
}

static int fts_n, fts_seq;
static int64_t fts_thread;
static void fts_hit(void *u, int64_t thread, int seq, int kind, const char *text) { (void)u; (void)text; (void)kind; fts_n++; fts_seq = seq; fts_thread = thread; }
static bool fts_find(const char *a, const char *b, yc_search q) {   /* its hits in fts_*; b: a second word, NULL none */
    const char *terms[2] = { a, b };
    fts_n = 0;
    q.terms = terms;
    q.nterms = b ? 2 : 1;
    q.limit = 10;
    return yc_store_search(&q, fts_hit, NULL);
}

static int outbox_rows(const char *path, int state) {   /* the rows as another reader sees them */
    sqlite3 *d = NULL;
    sqlite3_stmt *st = NULL;
    int n = -1;
    if (sqlite3_open(path, &d) == SQLITE_OK && sqlite3_prepare_v2(d, "SELECT COUNT(*) FROM bot_outbox WHERE state = ?", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int(st, 1, state);
        if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
    }
    sqlite3_finalize(st);
    sqlite3_close(d);
    return n;
}

static void count_item(void *u, const yc_item_row *r) { (void)r; ++*(int *)u; }

static int nrows;
static void on_chan(void *u, const yc_chan_row *c) {
    (void)u;
    nrows++;
    CHECK(c->bot == 3 && !strcmp(c->kind, "x") && !strcmp(c->owner, "u7") && !strcmp(c->owner_addr, "line-70") && !strcmp(c->config, "{\"sign\":\"s\"}") && c->enabled && c->owner_low && !c->saved);
}

/* batch 21 BT11: a channel's row, which message a question went as */
static void channels(void) {
    yc_chan_row c = { .bot = 3, .kind = "x", .enabled = true, .owner = "u7", .owner_addr = "u7", .members = "[]", .owner_low = true };
    int64_t id = yc_store_chan_save(&c);
    c.id = id; c.owner_addr = "line-70"; c.config = "{\"sign\":\"s\"}";
    CHECK(id > 0 && yc_store_chan_save(&c) == id);
    nrows = 0;
    yc_store_load_chans(on_chan, NULL);
    CHECK(nrows == 1);
    yc_ask_row a = { .bot = 3, .thread = 1, .question = "q", .created = 1 };
    int64_t ask = yc_store_ask_save(&a), out = yc_store_outbox_add(id, "line-70", "q", ask), plain = yc_store_outbox_add(id, "line-70", "x", 0);
    CHECK(yc_store_outbox_ask(out) == ask && yc_store_outbox_ask(plain) == 0 && yc_store_outbox_ask(99999) == 0);
    yc_store_ask_sent(ask, id, "m1");
    yc_store_ask_sent(ask + 50, id, "m2");   /* (no such question) */
    CHECK(yc_store_ask_of(id, "m1") == ask && !yc_store_ask_of(id, "m2") && !yc_store_ask_of(id + 1, "m1"));
    a.id = ask; a.state = 1; a.answered = 2;
    yc_store_ask_save(&a);
    CHECK(!yc_store_ask_of(id, "m1"));   /* (answered: a reply to it is a message as any) */
    yc_store_ask_sent(ask, id, "m1");
    CHECK(!yc_store_ask_of(id, "m1"));
    yc_store_chan_delete(id);
    nrows = 0;
    yc_store_load_chans(on_chan, NULL);
    CHECK(nrows == 0);
}

static bool find_row(void *u, int64_t thread, int seq, const char *title, const char *output, const char *detail) {
    (void)thread; (void)title; (void)output; (void)detail;
    *(int *)u = seq;
    return true;
}

static char a_group_got[64];
static void a_group(void *u, int64_t id, int64_t project, const char *name) {
    (void)u; (void)id; (void)project;
    size_t n = strlen(a_group_got);
    snprintf(a_group_got + n, sizeof a_group_got - n, "%s ", name);
}

/* 48 (plan 30): the setups agreed to until now are in their worktrees' options: they get a table of their own */
static void consents(const char *path) {
    raw(path, "DROP TABLE command_consents; PRAGMA user_version = 47;"
              "INSERT INTO worktrees(project_id, path, opts, created) VALUES(1, '/w/yes', '{\"setup\":\"make it''s\",\"wait\":true}', 5), (1, '/w/twice', '{\"setup\":\"make it''s\"}', 6),"
              " (1, '/w/odd', 'not json', 7), (1, '/w/none', '{\"base\":\"head\"}', 8), (1, '/w/number', '{\"setup\":7}', 9), (1, '/w/null', NULL, 10);");
    CHECK(yc_store_open(path));
    CHECK(yc_store_consented(1, YC_CONSENT_SETUP, "make it's"));
    CHECK(!yc_store_consented(1, YC_CONSENT_SETUP, "make it") && !yc_store_consented(1, YC_CONSENT_SETUP, "7") && !yc_store_consented(1, YC_CONSENT_SETUP + 1, "make it's"));
    int64_t p = yc_store_add_project("agreed", "/agreed");
    CHECK(!yc_store_consented(p, YC_CONSENT_SETUP, "make it's"));
    char c[16];
    for (int i = 0; i < 25; i++) { snprintf(c, sizeof c, "c%d", i); yc_store_consent(p, YC_CONSENT_SETUP, c); }
    CHECK(yc_store_consented(p, YC_CONSENT_SETUP, "c24") && yc_store_consented(p, YC_CONSENT_SETUP, "c5") && !yc_store_consented(p, YC_CONSENT_SETUP, "c4"));   /* the latest 20 */
    CHECK(yc_store_consented(1, YC_CONSENT_SETUP, "make it's"));
    yc_store_delete_project(p);
    while (yc_store_purge_step()) {}
    CHECK(!yc_store_consented(p, YC_CONSENT_SETUP, "c24"));   /* gone with it */
    yc_store_close();
}

/* ---- 49 (plan 30): the lists of work ---- */

static bool has(char *json, const char *what) {   /* (json freed) */
    bool yes = json && strstr(json, what);
    if (!yes) fprintf(stderr, "not there: %s\n  in: %.600s\n", what, json ? json : "(null)");
    free(json);
    return yes;
}

static void lists(const char *path) {
    CHECK(yc_store_open(path));
    int64_t p = yc_store_add_project("listed", "/listed"), other = yc_store_add_project("another", "/another");
    int64_t id = yc_store_lead_add(p), id2 = yc_store_lead_add(other);
    CHECK(id > 0 && id2 > id && yc_store_lead_add(p) == 0 && yc_store_lead_add(999999) == 0);   /* one a project; none of no project */
    CHECK(yc_store_work_last() == 0);
    yc_lead *l = yb_calloc(1, sizeof *l);
    l->id = id;
    l->project = p;
    l->thread = 7;
    l->mode = YC_LEAD_AUTO;
    l->together = 2;
    l->who = yb_strdup("{\"agent\":\"codex\",\"model\":\"m\"}");
    yc_store_begin();
    yc_store_lead_put(l);
    yc_work *a = yc_lead_add(l, 11), *b = yc_lead_add(l, 12), *c = yc_lead_add(l, 13);
    a->title = yb_strdup("第一件");
    a->project = p;
    a->state = YC_WORK_BACK;
    a->source = YC_WORK_SAID;
    a->said[a->nsaid++] = (yc_said){ yb_strdup("加个标签筛选"), 7, 41 };
    a->said[a->nsaid++] = (yc_said){ yb_strdup("typed into the list"), 0, 0 };
    a->done = yb_strdup("done when");
    a->brief = yb_strdup("start at x.c");
    a->touches = yb_strdup("src/a\nsrc/b");
    a->who = yb_strdup("{\"role\":\"reviewer\"}");
    a->flags = YC_WORKF_LOOK;
    a->thread = 21; a->was = 20; a->fails = 2; a->backs = 1;
    a->report = yb_strdup("did it"); a->files = yb_strdup("x.c +1 -2");
    a->branch = yb_strdup("ycode/x-11"); a->tree = yb_strdup("/w/x"); a->base = yb_strdup("abc");
    a->tokens = 1234567; a->created = 100; a->started = 200; a->asked = 300;
    b->title = yb_strdup("the second"); b->project = p; b->state = YC_WORK_QUEUED; b->after[b->nafter++] = 11; b->created = 101;
    b->gone = 5; b->gone_title = yb_strdup("gone one");
    c->title = yb_strdup("over"); c->project = p; c->state = YC_WORK_MERGED; c->created = 102; c->ended = 500;
    b->place = 1; a->place = 2; c->place = 3;
    for (int i = 0; i < 3; i++) yc_store_work_put(id, l->works[i]);
    CHECK(yc_store_commit());
    CHECK(yc_store_work_last() == 13);
    /* read back: the unfinished in their order, each as it was; the other project's list empty */
    yc_lead *r = yc_store_leads(0);
    CHECK(r && r->id == id && r->project == p && r->thread == 7 && r->mode == YC_LEAD_AUTO && r->together == 2 && r->who && strstr(r->who, "codex") && r->nworks == 2);
    CHECK(r && r->next && r->next->id == id2 && !r->next->nworks && r->next->together == 1 && !r->next->who && !r->next->next);
    if (r && r->nworks == 2) {
        const yc_work *x = r->works[1], *y = r->works[0];
        CHECK(x->id == 11 && y->id == 12 && x->project == p && x->state == YC_WORK_BACK && x->source == YC_WORK_SAID && !strcmp(x->title, "第一件") && x->place == 2);
        CHECK(x->nsaid == 2 && !strcmp(x->said[0].text, "加个标签筛选") && x->said[0].thread == 7 && x->said[0].seq == 41 && x->said[1].thread == 0);
        CHECK(!strcmp(x->done, "done when") && !strcmp(x->brief, "start at x.c") && !strcmp(x->touches, "src/a\nsrc/b") && strstr(x->who, "reviewer"));
        CHECK(x->flags == YC_WORKF_LOOK && x->thread == 21 && x->was == 20 && x->fails == 2 && x->backs == 1 && !strcmp(x->report, "did it") && !strcmp(x->files, "x.c +1 -2"));
        CHECK(!strcmp(x->branch, "ycode/x-11") && !strcmp(x->tree, "/w/x") && !strcmp(x->base, "abc") && x->tokens == 1234567);
        CHECK(x->created == 100 && x->started == 200 && x->ended == 0 && x->asked == 300 && !x->watch && !x->changed);
        CHECK(y->nafter == 1 && y->after[0] == 11 && y->gone == 5 && !strcmp(y->gone_title, "gone one") && !y->done && !y->who && !y->nsaid);
    }
    while (r) { yc_lead *n = r->next; yc_lead_free(r); r = n; }
    CHECK(yc_store_work_state(id, 13) == YC_WORK_MERGED && yc_store_work_state(id, 12) == YC_WORK_QUEUED && yc_store_work_state(id2, 13) == -1 && yc_store_work_state(id, 14) == -1);
    r = yc_store_leads(other);   /* (one project's: taken back on the list) */
    CHECK(r && r->id == id2 && !r->next);
    yc_lead_free(r);
    yc_work *over[4] = { 0 };
    CHECK(yc_store_works_over(id, 0, over, 4) == 1 && over[0]->id == 13);
    yc_work_free(over[0]);
    CHECK(yc_store_works_over(id, 12, over, 4) == 0 && yc_store_works_over(id2, 13, over, 4) == 0);   /* (not finished; another list's) */
    /* what the clients are given of them */
    size_t n = 0;
    CHECK(has(yc_store_work_json(13, NULL, &n), "\"title\":\"over\""));
    CHECK(has(yc_store_work_json(99, NULL, &n), "{}"));
    CHECK(has(yc_store_work_json(12, "{\"id\":12,\"title\":\"as the loop has it\"}", &n), "as the loop has it\",\"log\":[]"));
    /* the record: shown without the rows that are for the numbers, the numbers with them */
    const int64_t now = (int64_t)time(NULL);
    yc_store_begin();
    yc_store_lead_note(id, &(yc_lead_note){ 11, now, YC_WORK_SAID, YC_WL_ADDED, YC_BY_LEAD, NULL });
    yc_store_lead_note(id, &(yc_lead_note){ 11, now, 1000, YC_WL_BACK, YC_BY_WORKER, NULL });
    yc_store_lead_note(id, &(yc_lead_note){ 11, now, 0, YC_WL_RETURNED, YC_BY_PERSON, "not that" });
    yc_store_lead_note(id, &(yc_lead_note){ 0, now, 500, YC_WL_TURN, YC_BY_PERSON, NULL });
    yc_store_lead_note(id, &(yc_lead_note){ 11, now, 90, YC_WL_WAITED, YC_BY_PERSON, NULL });
    yc_store_lead_note(id, &(yc_lead_note){ 11, now, 30, YC_WL_WAITED, YC_BY_PERSON, NULL });
    yc_store_lead_note(id, &(yc_lead_note){ 11, now, 40, YC_WL_WAITED, YC_BY_PERSON, NULL });
    yc_store_lead_note(id, &(yc_lead_note){ 13, now, 0, YC_WL_MERGED, YC_BY_APP, NULL });
    CHECK(yc_store_commit());
    char *log = yc_store_lead_log_json(p, 0, &n);
    CHECK(log && strstr(log, "\"total\":4") && strstr(log, "\"text\":\"not that\"") && strstr(log, "\"title\":\"第一件\""));
    CHECK(log && strstr(log, "\"done\":1,\"said\":2,\"returned\":1,\"tokens\":1500,\"lead_tokens\":500,\"waited\":40"));   /* said: the one returned, the turn */
    if (log && !strstr(log, "\"waited\":40")) fprintf(stderr, "%s\n", log);
    free(log);
    CHECK(has(yc_store_lead_log_json(p, 1, &n), "\"rows\":[],\"decided\":"));
    CHECK(has(yc_store_lead_log_json(other, 0, &n), "{\"total\":0,\"rows\":[],\"decided\":0,\"weeks\":[]}"));
    yc_store_lead_note(id, &(yc_lead_note){ 13, now, 0, YC_WL_DECIDED, YC_BY_LEAD, "{\"what\":\"1\"}" });
    CHECK(has(yc_store_lead_decided_json(p, 0, &n), "{\"total\":1,\"rows\":[{\"id\"") && has(yc_store_lead_log_json(p, 0, &n), "\"decided\":1,") && has(yc_store_lead_decided_json(p, 1, &n), "\"rows\":[]"));
    CHECK(has(yc_store_lead_decided_json(p, 0, &n), "\"decided\":{\"what\":\"1\"},\"work\":13,\"title\":\"over\"}"));   /* (as it is, not a text with JSON in it) */
    yc_store_lead_note(id, &(yc_lead_note){ 13, now, 0, YC_WL_DECIDED, YC_BY_LEAD, "{\"what\":" });   /* (cut short: a row without it) */
    CHECK(has(yc_store_lead_decided_json(p, 0, &n), "\"kind\":17,\"whose\":1,\"work\":13,"));
    CHECK(has(yc_store_work_json(11, "{\"id\":11}", &n), "\"text\":\"not that\""));
    int done = 0;
    int64_t tokens = 0;
    yc_store_lead_since(id, now - 10, &done, &tokens);
    CHECK(done == 1 && tokens == 1500);
    yc_store_lead_since(id, now + 10, &done, &tokens);
    CHECK(done == 0 && tokens == 0);
    /* a page of the finished, the last first; past 500 the oldest go; 5000 rows of the record */
    yc_store_begin();
    for (int i = 0; i < 520; i++) {
        yc_work w = { .id = 100 + i, .project = p, .state = i % 3 ? YC_WORK_MERGED : YC_WORK_DROPPED, .title = i == 300 ? "The Login page" : "w", .created = i, .ended = 1000 + i };
        yc_store_work_put(id, &w);
    }
    for (int i = 0; i < 5200; i++) yc_store_lead_note(id, &(yc_lead_note){ 11, now, i, YC_WL_CHANGED, YC_BY_LEAD, NULL });
    yc_store_works_trim(id);
    CHECK(yc_store_commit());
    char *page = yc_store_lead_done_json(p, NULL, 0, &n);
    CHECK(page && strstr(page, "\"total\":500") && strstr(page, "\"id\":619") && strstr(page, "\"id\":570") && !strstr(page, "\"id\":569"));
    free(page);
    page = yc_store_lead_done_json(p, "login", 0, &n);
    CHECK(page && strstr(page, "\"total\":1,") && strstr(page, "\"id\":400,"));
    free(page);
    CHECK(has(yc_store_lead_done_json(p, "nowhere", 0, &n), "{\"total\":0,\"works\":[]}"));
    page = yc_store_lead_done_json(p, NULL, 9, &n);
    CHECK(page && strstr(page, "\"id\":120,") && !strstr(page, "\"id\":119,"));
    free(page);
    CHECK(yc_store_work_state(id, 13) == -1 && yc_store_work_state(id, 11) == YC_WORK_BACK && yc_store_work_last() == 619);   /* (the unfinished stay) */
    log = yc_store_lead_log_json(p, 0, &n);
    CHECK(log && (strstr(log, "\"total\":50") && !strstr(log, "\"total\":50,")) && !strstr(log, "not that"));   /* 5000, and those since it was looked at last */
    free(log);
    /* gone with its project; the numbers are not given again */
    yc_store_delete_project(p);
    while (yc_store_purge_step()) {}
    r = yc_store_leads(0);
    CHECK(r && r->id == id2 && !r->next && yc_store_work_state(id, 11) == -1 && yc_store_work_last() == 619);
    while (r) { yc_lead *x = r->next; yc_lead_free(r); r = x; }
    yc_lead_free(l);
    yc_store_close();
}

void test_store(void) {
    char path[1100], dir[1024];
    if (!unit_tmpdir(dir, sizeof dir, "ycode-unit-store")) { CHECK(false); return; }
    snprintf(path, sizeof path, "%s/state.db", dir);
    remove(path);
    /* a database at schema 10: what 11 and later add taken away, two threads in one worktree, one in another, one in none.
     * Every later step must be taken away here, or the migration stops at that step and the ones after go untested
     * (12-05: role, 21, was left in from 12-01 on: the run stopped at 21, said so on stderr, and passed) */
    CHECK(yc_store_open(path));
    yc_store_close();
    const int latest = version_of(path);
    raw(path, "DROP TRIGGER items_fts_ai; DROP TRIGGER items_fts_ad; DROP TRIGGER items_fts_au; DROP TABLE items_fts; DROP TABLE worktrees; ALTER TABLE threads DROP COLUMN deleted; ALTER TABLE projects DROP COLUMN deleted; ALTER TABLE threads DROP COLUMN worktree_id; ALTER TABLE threads DROP COLUMN refs_ns; ALTER TABLE threads DROP COLUMN agent_next; ALTER TABLE threads DROP COLUMN origin;"
              "ALTER TABLE threads DROP COLUMN resume_at; ALTER TABLE threads DROP COLUMN limit_until; ALTER TABLE threads DROP COLUMN limit_item;"
              "DROP TABLE bots; DROP TABLE automations; DROP TABLE bot_runs; DROP TABLE bot_memory_history; DROP TABLE bot_memory_pending; DROP TABLE bot_asks;"   /* 18, 19, 24, 38 */
              "DROP TABLE bot_channels; DROP TABLE bot_events; DROP TABLE bot_places; DROP TABLE bot_outbox; DROP TABLE bot_ask_sent; ALTER TABLE threads DROP COLUMN bot_low;"   /* 37, 38 */
              "ALTER TABLE threads DROP COLUMN role; ALTER TABLE threads DROP COLUMN driven; ALTER TABLE items DROP COLUMN detail; ALTER TABLE threads DROP COLUMN config_now;"   /* 21, 22, 26, 27 */
              "ALTER TABLE threads DROP COLUMN turn_open; ALTER TABLE threads DROP COLUMN queue_held; ALTER TABLE threads DROP COLUMN report_quiet;"
              "ALTER TABLE threads DROP COLUMN driven_turns; ALTER TABLE threads DROP COLUMN cap_wait; ALTER TABLE threads DROP COLUMN spent; ALTER TABLE threads DROP COLUMN taken;"   /* 28, 29, 31 */
              "ALTER TABLE threads DROP COLUMN seen_turn; ALTER TABLE threads DROP COLUMN auto_approve; ALTER TABLE projects DROP COLUMN sort_order; ALTER TABLE projects DROP COLUMN icon;"   /* 32, 33 */
              "DROP TABLE spaces; ALTER TABLE projects DROP COLUMN space_id;"   /* 39 */
              "DROP TABLE thread_worktrees; ALTER TABLE threads DROP COLUMN at_worktree;"   /* 40 */
              "DROP TABLE project_intros; DROP TABLE group_members; ALTER TABLE projects DROP COLUMN kind;"   /* 41, 42 */
              "ALTER TABLE threads DROP COLUMN account_ok;"   /* 44 */
              "DROP TABLE command_consents;"   /* 48 */
              "DROP TABLE work_log; DROP TABLE works; DROP TABLE leads; ALTER TABLE threads DROP COLUMN part_told; ALTER TABLE threads DROP COLUMN work;"   /* 49 */
              "PRAGMA user_version = 10;"
              "INSERT INTO projects(id, name, path) VALUES(1, 'p', '/p');"
              "INSERT INTO threads(id, project_id, title, branch, worktree, created) VALUES(1, 1, 'a', 'ycode/thread-1', '/w/one', 1),"
              " (2, 1, 'b', 'ycode/thread-1', '/w/one', 2), (3, 1, 'c', 'ycode/thread-3', '/w/three', 3), (4, 1, 'd', 'main', NULL, 4);"
              "UPDATE threads SET want_config = '{\"mode\":\"untrusted\"}' WHERE id = 3;"
              "INSERT INTO items(thread_id, seq, kind, text) VALUES(4, 1, 1, 'an old message about the worktrees'), (4, 2, 2, '修复登录页面的跳转问题'),"
              " (4, 3, 4, 'edit');");   /* F3: items of before the search: found once backfilled */
    CHECK(yc_store_open(path));
    CHECK(latest > 10 && version_of(path) == latest);   /* every step taken, none stopped at */
    {   /* a copy from before the migration, at the schema it had */
        char bk[1200];
        snprintf(bk, sizeof bk, "%s/backup/state-v10.sqlite", dir);
        CHECK(version_of(bk) == 10);
    }
    /* a path another project's row has (a deleted one waiting for the purge too): not added, 0, never that row's id or another's
     * (12-05: the last insert's id came back, a bot's home became the person's project, deleting the bot deleted it) */
    CHECK(yc_store_add_project("again", "/p") == 0);
    {   /* 41: a project's intro: put, put again, gone with it */
        int64_t w = yc_store_add_project("w", "/with-intro");
        yc_store_put_intro(w, "{\"WHAT\":{\"text\":\"one\"}}");
        yc_store_put_intro(w, "{\"WHAT\":{\"text\":\"two\"}}");
        int seen = 0;
        yc_store_load_intros(0, an_intro, &seen);
        yc_store_load_intros(w, an_intro, &seen);
        yc_store_load_intros(w + 1, an_intro, &seen);
        CHECK(seen == 2);
        yc_store_set_aside_project(w);
        yc_store_load_intros(0, an_intro, &seen);
        CHECK(seen == 2 && yc_store_take_back_project("/with-intro") == w);
        yc_store_load_intros(w, an_intro, &seen);
        CHECK(seen == 3);
        yc_store_delete_project(w);
        while (yc_store_purge_step()) {}
        yc_store_load_intros(0, an_intro, &seen);
        CHECK(seen == 3);
    }
    {   /* 42: a project group: its members in their order, one set aside among them still, one deleted not, none left without the group */
        int64_t g = yc_store_add_project("g", "/group"), a = yc_store_add_project("a", "/member-a"), b = yc_store_add_project("b", "/member-b");
        yc_store_project_group(g);
        yc_store_group_members(g, (int64_t[]){ b, a }, 2);
        a_group_got[0] = 0;
        yc_store_load_groups(a_group, NULL);
        CHECK(!strcmp(a_group_got, "b a "));
        yc_store_group_members(g, (int64_t[]){ a, b, a }, 3);
        yc_store_set_aside_project(b);
        a_group_got[0] = 0;
        yc_store_load_groups(a_group, NULL);
        CHECK(!strcmp(a_group_got, "a b "));
        yc_store_delete_project(b);
        while (yc_store_purge_step()) {}
        a_group_got[0] = 0;
        yc_store_load_groups(a_group, NULL);
        CHECK(!strcmp(a_group_got, "a "));
        yc_store_delete_project(g);
        a_group_got[0] = 0;
        yc_store_load_groups(a_group, NULL);
        CHECK(!a_group_got[0]);
        yc_store_delete_project(a);
        while (yc_store_purge_step()) {}
    }
    CHECK(yc_store_project_path_taken("/p") && !yc_store_project_path_taken("/nowhere"));
    seen s = { 0 };
    yc_store_load(&(yc_store_load_cb){ on_project, on_thread }, &s);
    CHECK(s.n == 4);
    /* batch 14 D1 (schemas 32, 33): the projects in their order (their ids' until now), no icon; a thread's turns there
     * count as seen; a new project goes last; an order written is the order loaded; the last turn seen kept */
    CHECK(projects_seen.n == 1 && projects_seen.id[0] == 1 && projects_seen.order[0] == 1 && !strcmp(projects_seen.icon[0], "(null)"));
    {
        int64_t q = yc_store_add_project("q", "/q"), r2 = yc_store_add_project("r", "/r");
        CHECK(q > 1 && r2 > q);
        int64_t order[3] = { r2, 1, q };
        yc_store_project_order(order, 3);
        yc_store_project_icon(q, "-");
        yc_store_thread_seen(4, 7);
        memset(&projects_seen, 0, sizeof projects_seen);
        seen_turn_of = -1;
        yc_store_load(&(yc_store_load_cb){ on_project, on_thread_seen }, NULL);
        CHECK(projects_seen.n == 3 && projects_seen.id[0] == r2 && projects_seen.id[1] == 1 && projects_seen.id[2] == q);
        CHECK(projects_seen.order[0] == 1 && projects_seen.order[2] == 3 && !strcmp(projects_seen.icon[2], "-"));
        CHECK(seen_turn_of == 7);
        CHECK(auto_of == 0);   /* batch 15 AA3 (schema 35): off for every thread migrated */
        yc_store_set_auto(4, true);
        auto_of = -1;
        yc_store_load(&(yc_store_load_cb){ on_project, on_thread_seen }, NULL);
        CHECK(auto_of == 1);
        yc_store_set_auto(4, false);
        int64_t last = yc_store_add_project("s", "/s");   /* after the highest place */
        memset(&projects_seen, 0, sizeof projects_seen);
        yc_store_load(&(yc_store_load_cb){ on_project, on_thread_seen }, NULL);
        CHECK(projects_seen.n == 4 && projects_seen.id[3] == last && projects_seen.order[3] == 4);
        yc_store_delete_project(q); yc_store_delete_project(r2); yc_store_delete_project(last);
    }
    {   /* SC11: the answers given up: the newest YC_OUTBOX_LOST_KEPT stay, for YC_OUTBOX_LOST_DAYS; the ones waiting are never tidied */
        for (int i = 0; i < YC_OUTBOX_LOST_KEPT + 20; i++) yc_store_outbox_set(yc_store_outbox_add(9, "1", "lost", 0), 2, 0, "no");
        int64_t wait = yc_store_outbox_add(9, "1", "waiting", 0);
        CHECK(outbox_rows(path, 2) == YC_OUTBOX_LOST_KEPT && outbox_rows(path, 0) == 1);
        yc_store_outbox_tidy((int64_t)time(NULL) + (YC_OUTBOX_LOST_DAYS - 1) * 86400LL);
        CHECK(outbox_rows(path, 2) == YC_OUTBOX_LOST_KEPT);
        yc_store_outbox_tidy((int64_t)time(NULL) + (YC_OUTBOX_LOST_DAYS + 1) * 86400LL);
        CHECK(outbox_rows(path, 2) == 0 && outbox_rows(path, 0) == 1);
        yc_store_outbox_set(wait, 0, 500, "not there");
        CHECK(yc_store_outbox_next() == 500 && yc_store_outbox_now(9, "else") == 0 && yc_store_outbox_now(8, "not there") == 0 && yc_store_outbox_next() == 500);
        CHECK(yc_store_outbox_now(9, "not there") == 1 && yc_store_outbox_next() == 1);
        yc_store_outbox_set(wait, 1, 0, NULL);
        CHECK(yc_store_outbox_next() == 0);
    }
    int64_t one = 0, three = 0;
    int none = 0, ready = 0;
    for (int i = 0; i < s.n; i++) {   /* newest first: d, c, b, a */
        if (!s.wt[i]) none++;
        if (s.state[i] == YC_WT_READY) ready++;
    }
    one = s.wt[3];
    three = s.wt[1];
    CHECK(none == 1 && ready == 3);
    CHECK(one && one == s.wt[2] && three && three != one);   /* one row a folder, shared by its threads */
    CHECK(!strcmp(s.want[1], "{\"mode\":\"untrusted\"}"));   /* schema 10's column kept */
    yc_wt_row r;
    CHECK(yc_store_wt_get(one, &r) && r.path && !strcmp(r.path, "/w/one") && r.managed && r.state == YC_WT_READY && r.project == 1);
    yc_wt_row_free(&r);
    /* a new one: being made, then ready with its start; the same path again is the same row */
    int64_t n = yc_store_wt_add(1, "/w/new", "ycode/t9", YC_WT_PREPARING);
    CHECK(n > 0 && n != one && n != three);
    int64_t ids[4];
    CHECK(yc_store_wt_in_state(YC_WT_PREPARING, ids, 4) == 1 && ids[0] == n);
    yc_store_wt_set(n, YC_WT_READY, 0, "main", "0123456789012345678901234567890123456789");
    CHECK(yc_store_wt_get(n, &r) && r.state == YC_WT_READY && r.base_oid && !strcmp(r.base_ref, "main"));
    yc_wt_row_free(&r);
    CHECK(yc_store_wt_add(1, "/w/new", "ycode/t9", YC_WT_PREPARING) == n);
    CHECK(yc_store_wt_in_state(YC_WT_PREPARING, ids, 4) == 1);
    /* a thread's id is never given again, a deleted last one's included (its worktree's folder is named by it) */
    int64_t a = yc_store_add_thread(1, "x", "mock");
    yc_store_delete_thread(a);
    int64_t b = yc_store_add_thread(1, "y", "mock");
    CHECK(a > 4 && b == a + 1);
    {   /* C7: a deleted thread's items go a step at a time; it is not loaded meanwhile, and gone at the end */
        for (int i = 0; i < 1200; i++) { yc_item_row ir = { b, i + 1, 2, 0, 0, "x", NULL, NULL, NULL, false }; yc_store_put_item(&ir); }
        yc_store_delete_thread(b);
        int steps = 0;
        while (yc_store_purge_step() && steps < 100) steps++;
        CHECK(steps >= 3 && steps < 100);   /* 1200 items: three steps of 500, then the thread */
        seen s2 = { 0 };
        yc_store_load(&(yc_store_load_cb){ on_project, on_thread }, &s2);
        bool there = false;
        for (int i = 0; i < s2.n; i++) there |= s2.id[i] == b;
        CHECK(!there);
    }
    {   /* a project's id is never given again either: the last one removed (the purge takes its row) leaves its id behind */
        int64_t p1 = yc_store_add_project("gone", "/tmp/ycode-unit-gone-project");
        yc_store_delete_project(p1);
        int steps = 0;
        while (yc_store_purge_step() && steps < 100) steps++;
        int64_t p2 = yc_store_add_project("next", "/tmp/ycode-unit-next-project");
        CHECK(p1 > 0 && p2 == p1 + 1);
    }
    {   /* nor an automation's (plan 25 OT9): the cards of a conversation name it by its id */
        yc_auto_row ar = { 0, 1, "one", "do it", "0 9 * * *" };
        int64_t a1 = yc_store_auto_save(&ar);
        ar.id = a1; ar.name = "one, renamed";
        CHECK(a1 > 0 && yc_store_auto_save(&ar) == a1);
        yc_store_auto_delete(a1);
        ar.id = 0;
        int64_t a2 = yc_store_auto_save(&ar);
        CHECK(a2 == a1 + 1);
        yc_store_auto_delete(a2);
    }
    {   /* 12-10: a project removed from the list keeps its threads: not loaded while set aside, nor purged; its folder added
         * again brings it back with them (loaded alone, too). Deleted (a bot's): its threads with it */
        int64_t pa = yc_store_add_project("aside", "/tmp/ycode-unit-aside");
        int64_t ta = yc_store_add_thread(pa, "kept", "mock");
        yc_store_add_thread(pa, "kept too", "mock");
        aside_project = pa;
        yc_store_set_aside_project(pa);
        while (yc_store_purge_step()) {}
        aside_threads = 0;
        yc_store_load(&(yc_store_load_cb){ on_project_none, on_thread_aside }, NULL);
        CHECK(aside_threads == 0);
        CHECK(yc_store_take_back_project("/tmp/ycode-unit-nothing") == 0);
        CHECK(yc_store_take_back_project("/tmp/ycode-unit-aside") == pa);
        aside_threads = 0;
        yc_store_load_project(pa, &(yc_store_load_cb){ on_project_none, on_thread_aside }, NULL);
        CHECK(aside_threads == 2);
        yc_store_delete_project(pa);
        while (yc_store_purge_step()) {}
        aside_threads = 0;
        yc_store_load(&(yc_store_load_cb){ on_project_none, on_thread_aside }, NULL);
        CHECK(aside_threads == 0 && ta > 0);
        CHECK(yc_store_take_back_project("/tmp/ycode-unit-aside") == 0);   /* (purged with its threads) */
    }
    /* F3: the search. The old items once backfilled (not before), any script; a new one at once; one written over: its new
     * words, not its old; a tool's text is not searched */
    fts_n = 0;
    CHECK(fts_find("worktrees", NULL, (yc_search){ 0 }) && fts_n == 0);
    while (yc_store_fts_backfill()) {}
    fts_n = 0;
    CHECK(fts_find("worktrees", NULL, (yc_search){ 0 }) && fts_n == 1 && fts_seq == 1 && fts_thread == 4);
    fts_n = 0;
    CHECK(fts_find("登录页", NULL, (yc_search){ .thread = 4 }) && fts_n == 1 && fts_seq == 2);
    fts_n = 0;
    CHECK(fts_find("edit", NULL, (yc_search){ 0 }) && fts_n == 0);   /* kind 4, a tool's */
    yc_item_row nr = { 4, 5, 2, 0, 0, "a reply that says platypus", NULL, NULL, NULL, false };
    yc_store_put_item(&nr);
    fts_n = 0;
    CHECK(fts_find("platypus", NULL, (yc_search){ 0 }) && fts_n == 1 && fts_seq == 5);
    nr.text = "now it says wombat";
    yc_store_put_item(&nr);   /* (INSERT OR REPLACE: its old words out by the delete trigger) */
    fts_n = 0;
    CHECK(fts_find("platypus", NULL, (yc_search){ 0 }) && fts_n == 0);
    fts_n = 0;
    CHECK(fts_find("wombat", NULL, (yc_search){ 0 }) && fts_n == 1);
    fts_n = 0;
    {   /* plan 29 BR1: a word under three characters is in no trigram: compared with the newest messages; beside a longer one, with what that found */
        yc_item_row a = { 4, 6, 1, 0, 0, "上次的部署是证书过期了 100%", NULL, NULL, NULL, false }, b1 = { 3, 6, 2, 0, 0, "部署好了，证书过期已经换过", NULL, NULL, NULL, false };
        yc_store_put_item(&a);
        yc_store_put_item(&b1);
        CHECK(fts_find("wo", NULL, (yc_search){ 0 }) && fts_n >= 1);   /* (wombat's among them) */
        CHECK(fts_find("部署", NULL, (yc_search){ 0 }) && fts_n == 2 && fts_thread == 4);   /* newest first: thread 3's, then 4's */
        CHECK(fts_find("部署", NULL, (yc_search){ .thread = 4 }) && fts_n == 1 && fts_seq == 6);
        CHECK(fts_find("部署", "证书过期", (yc_search){ 0 }) && fts_n == 2);
        CHECK(fts_find("部署", "好了", (yc_search){ 0 }) && fts_n == 1 && fts_thread == 3);
        CHECK(fts_find("证书过期", "上次", (yc_search){ 0 }) && fts_n == 1 && fts_thread == 4);
        CHECK(fts_find("0%", NULL, (yc_search){ 0 }) && fts_n == 1);
        CHECK(fts_find("_%", NULL, (yc_search){ 0 }) && fts_n == 0);   /* LIKE's own signs: as they are */
        int64_t only[1] = { 3 };
        CHECK(fts_find("部署", NULL, (yc_search){ .threads = only, .nthreads = 1 }) && fts_n == 1 && fts_thread == 3);
        CHECK(fts_find("证书过期", NULL, (yc_search){ .threads = only, .nthreads = 1 }) && fts_n == 1 && fts_thread == 3);
        CHECK(fts_find("部署", NULL, (yc_search){ .threads = only, .nthreads = 0 }) && fts_n == 0);   /* none it may see */
        CHECK(fts_find("部署", NULL, (yc_search){ .but = 4, .but_from = 6 }) && fts_n == 1 && fts_thread == 3);
        CHECK(fts_find("部署", NULL, (yc_search){ .but = 4, .but_from = 7 }) && fts_n == 2);
        const char *one = "部署", *three = "证书过期";
        yc_search q = { .terms = &one, .nterms = 1, .limit = 1 };
        CHECK(yc_store_search(&q, fts_hit, NULL) && q.recent && !q.late);
        q.terms = &three;
        CHECK(yc_store_search(&q, fts_hit, NULL) && !q.recent);
        /* past the newest YC_SEARCH_RECENT messages a short word is not looked for, a longer one is; out of time: what was found, said */
        char sql[400];
        yb_snprintf(sql, sizeof sql, "WITH RECURSIVE n(k) AS (SELECT 1 UNION ALL SELECT k + 1 FROM n WHERE k < %d) INSERT INTO items(thread_id, seq, kind, text) SELECT 3, 1000 + k, 2, 'filler' FROM n", YC_SEARCH_RECENT);
        raw(path, sql);
        CHECK(fts_find("部署", NULL, (yc_search){ 0 }) && fts_n == 0);
        CHECK(fts_find("部署", "证书过期", (yc_search){ 0 }) && fts_n == 2);
        const char *none = "zq";
        q = (yc_search){ .terms = &none, .nterms = 1, .limit = 10, .secs = 1e-9 };
        CHECK(yc_store_search(&q, fts_hit, NULL) && q.late);
        raw(path, "DELETE FROM items WHERE thread_id = 3 AND seq > 1000");
        char *s1 = yc_search_around("one\ntwo PLATYPUS three", "platypus", 4, 3);
        CHECK(!strcmp(s1, "\xe2\x80\xa6two PLATYPUS th\xe2\x80\xa6"));
        free(s1);
        s1 = yc_search_around("\xe5\xbe\x88\xe9\x95\xbf\xe7\x9a\x84\xe9\x83\xa8\xe7\xbd\xb2", "\xe9\x83\xa8\xe7\xbd\xb2", 4, 3);   /* cut at whole characters */
        CHECK(!strcmp(s1, "\xe2\x80\xa6\xe9\x95\xbf\xe7\x9a\x84\xe9\x83\xa8\xe7\xbd\xb2"));
        free(s1);
    }
    CHECK(fts_find("say \"quoted\" OR x", NULL, (yc_search){ 0 }));   /* quotes and words of FTS's own: a phrase still */
    {   /* worktree step 6: the auto clean's candidates: ready, made by ycode, not kept, idle before the time asked */
        int64_t idle = yc_store_wt_add(1, "/w/idle", "ycode/idle", YC_WT_READY);
        int64_t kept = yc_store_wt_add(1, "/w/kept", "ycode/kept", YC_WT_READY);
        yc_store_wt_set_keep(kept, true);
        int64_t got[16];
        int k = yc_store_wt_idle((int64_t)time(NULL) + 10, got, 16);
        bool has_idle = false, has_kept = false;
        for (int i = 0; i < k; i++) { has_idle |= got[i] == idle; has_kept |= got[i] == kept; }
        CHECK(has_idle && !has_kept);
        CHECK(yc_store_wt_idle(0, got, 16) == 0);   /* none idle since before 1970 */
        size_t jn = 0;
        char *json = yc_store_storage_json(&jn);
        CHECK(json && strstr(json, "/w/idle") && strstr(json, "\"keep\":true"));
        free(json);
    }
    yc_store_close();
    /* opened again: nothing to migrate, nothing lost */
    CHECK(yc_store_open(path));
    CHECK(yc_store_wt_get(three, &r) && !strcmp(r.path, "/w/three"));
    yc_wt_row_free(&r);
    channels();
    yc_store_close();
    consents(path);
    lists(path);
    /* a newer build's database: not opened, not written, its schema told */
    {
        char sql[64];
        snprintf(sql, sizeof sql, "PRAGMA user_version = %d;", latest + 1);
        raw(path, sql);
        CHECK(!yc_store_open(path) && yc_store_newer() == latest + 1 && version_of(path) == latest + 1);
        yc_store_close();
        snprintf(sql, sizeof sql, "PRAGMA user_version = %d;", latest);
        raw(path, sql);
        CHECK(yc_store_open(path) && yc_store_newer() == 0);
        yc_store_close();
    }
    {   /* SC7: a full disk (the database not let grow): the write says so, the transaction is undone whole; room again: written */
        char full[1200];
        snprintf(full, sizeof full, "%s/full", dir);
        unit_setenv("YCODE_TEST_DB_FULL", full);
        CHECK(yc_store_open(path));
        char *big = malloc((8u << 20) + 1);
        memset(big, 'x', 8u << 20);
        big[8u << 20] = 0;
        /* (not "small": a macro of windows.h) */
        yc_item_row little = { 4, 900, 2, 0, 0, "small", NULL, NULL, NULL, false }, out = { 4, 901, 4, 0, 0, "t", NULL, NULL, big, false };
        CHECK(yc_store_failing() == NULL);
        FILE *f = fopen(full, "w");
        if (f) fclose(f);
        yc_store_begin();
        yc_store_put_item(&little);
        CHECK(!yc_store_put_item(&out));
        CHECK(!yc_store_commit());
        CHECK(yc_store_failing() != NULL);
        CHECK(!yc_store_put_item(&out));   /* by itself too */
        size_t n = 0;
        char *got = yc_store_read_output(4, 901, &n);
        CHECK(!got);
        free(got);
        remove(full);
        yc_store_begin();
        CHECK(yc_store_put_item(&little) && yc_store_put_item(&out));
        CHECK(yc_store_commit());
        yc_store_works();
        CHECK(yc_store_failing() == NULL);
        got = yc_store_read_output(4, 901, &n);
        CHECK(got && n == 8u << 20);
        free(got);
        /* plan 25 (RK_OWN_AT): the row whose detail names a thing, in the thread and in its sub-agents' */
        yc_item_row own = { 4, 902, IT_TOOL, 0, 0, "", "web-1 $ ls", NULL, NULL, false }, old = own;
        own.detail = "{\"own\":{\"t\":\"ssh_exec\",\"log\":71}}";
        old.seq = 903; old.title = "mcp__ycode__start_thread"; old.output = "Started thread 12: x"; old.detail = NULL;
        yc_store_begin();
        CHECK(yc_store_put_item(&own) && yc_store_put_item(&old));
        CHECK(yc_store_commit());
        int seen = 0;
        yc_store_find_row(4, "\"log\":71", "\x01", find_row, &seen);
        CHECK(seen == 902);
        seen = 0;
        yc_store_find_row(4, "\"thread\":12", "start_thread", find_row, &seen);
        CHECK(seen == 903);
        seen = 0;
        yc_store_find_row(5, "\"log\":71", "\x01", find_row, &seen);   /* (another's: not looked at) */
        CHECK(seen == 0);
        free(big);
        yc_store_close();
        uv_os_unsetenv("YCODE_TEST_DB_FULL");
    }
    {   /* SC8: the items' pages damaged: reading them fails, not "no items"; the index is another table's: read */
        sqlite3 *d = NULL;
        sqlite3_stmt *st = NULL;
        int root = 0, size = 0;
        CHECK(sqlite3_open(path, &d) == SQLITE_OK);
        sqlite3_exec(d, "PRAGMA wal_checkpoint(TRUNCATE)", NULL, NULL, NULL);
        if (sqlite3_prepare_v2(d, "SELECT rootpage, (SELECT page_size FROM pragma_page_size) FROM sqlite_master WHERE name = 'items'", -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
            root = sqlite3_column_int(st, 0);
            size = sqlite3_column_int(st, 1);
        }
        sqlite3_finalize(st);
        sqlite3_close(d);
        CHECK(root > 1 && size > 0);
        FILE *f = fopen(path, "r+b");
        CHECK(f != NULL);
        if (f) {
            fseek(f, (long)(root - 1) * size, SEEK_SET);
            for (int i = 0; i < size; i++) fputc(0x5a, f);
            fclose(f);
        }
        if (yc_store_open(path)) {
            int rows = 0;
            CHECK(!yc_store_read_items(4, count_item, &rows));
        }
        yc_store_close();
    }
    remove(path);
    char side[1200];
    snprintf(side, sizeof side, "%s-wal", path); remove(side);
    snprintf(side, sizeof side, "%s-shm", path); remove(side);
    unit_rmtree(dir);
}
