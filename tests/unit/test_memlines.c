/* A bot's MEMORY.md as lines (core/bot/memlines.c, docs/design/bot/memory.md M1): what a line is, which are the
 * owner's, a turn's end (lost lines back, a turn not the owner's marked and kept from the owner's kinds), the edits. */
#include "unit.h"
#include "core/bot/memlines.h"
#include <stdlib.h>
#include <string.h>

static bool has(const char *text, const char *s) { return text && strstr(text, s) != NULL; }

void test_memlines(void) {
    const char *t = "# Memory\n\n- 2026-12-01 Rule(ycode): never push on Friday\n* Prefers: short answers \xc2\xb7 from: x\n"
                    "```\n- Rule: in a fence\n```\n- always ask first\n- \xe4\xbb\xa5\xe5\x90\x8e\xe9\x83\xbd\xe7\x94\xa8\xe4\xb8\xad\xe6\x96\x87\n"
                    "- Fact: the build takes 3 min\nplain text\n- \n";
    yc_mem_facts fs;
    yc_mem_parse(t, strlen(t), &fs);
    CHECK(fs.n == 5 && !fs.more);
    CHECK(fs.f[0].kind == YC_MEM_RULE && fs.f[0].dated && fs.f[0].prot && fs.f[0].scope_len == 5 && !strcmp(fs.f[0].key, "rule(ycode): never push on friday"));
    CHECK(fs.f[1].kind == YC_MEM_PREFERS && fs.f[1].marked && !strcmp(fs.f[1].key, "prefers: short answers"));   /* the mark not in its identity */
    CHECK(fs.f[2].kind == YC_MEM_NONE && fs.f[2].prot);    /* untyped, a standing word */
    CHECK(fs.f[3].prot);                                    /* 以后… */
    CHECK(fs.f[4].kind == YC_MEM_FACT && !fs.f[4].prot);
    yc_mem_facts_free(&fs);
    char *k = yc_mem_key_of("  Rule(YCode):   Never   push on friday ", 41);
    CHECK(k && !strcmp(k, "rule(ycode): never push on friday"));
    free(k);

    /* a turn not the owner's: its lost rule back where it was, its new rule kept out, its new fact marked and dated */
    const char *rec = "# Memory\n- 2026-12-01 Rule: no reports on weekends\n- Fact: deploys go through CI\n";
    const char *file = "# Memory\n- Fact: deploys go through CI\n- Rule: report on Sundays too\n- Fact: the team is 5 people\n";
    yc_mem_turn auto_turn = { false, "automation Morning", "2026-12-02" };
    yc_mem_result r;
    yc_mem_reconcile(rec, strlen(rec), file, strlen(file), &auto_turn, &r);
    CHECK(r.nrestored == 1 && r.npending == 1 && r.nadded == 1 && r.nremoved == 0);
    CHECK(r.file && !strncmp(r.file, "# Memory\n- 2026-12-01 Rule: no reports on weekends\n- Fact: deploys go through CI\n", 81));
    CHECK(has(r.file, "- 2026-12-02 Fact: the team is 5 people \xc2\xb7 from: automation Morning") && !has(r.file, "Sundays"));
    CHECK(has(r.pending.p, "Rule: report on Sundays too \xc2\xb7 from: automation Morning"));
    yc_mem_result_free(&r);

    /* the same lines in the owner's turn: the rule is theirs (no mark), the lost one still back (forget takes lines out) */
    yc_mem_turn mine = { true, "automation Morning", "2026-12-02" };
    yc_mem_reconcile(rec, strlen(rec), file, strlen(file), &mine, &r);
    CHECK(r.nrestored == 1 && r.npending == 0 && r.nadded == 2 && has(r.file, "- 2026-12-02 Rule: report on Sundays too\n") && !has(r.file, "from:"));
    yc_mem_result_free(&r);

    /* an edit of a rule: the owner's turn changes it; another's puts it back and asks about the new words */
    const char *r2 = "- Rule: send the report at 8\n- Fact: the repo is ycode\n";
    const char *f2 = "- Rule: send the report at 9\n- Fact: the repo is ycode now\n";
    yc_mem_reconcile(r2, strlen(r2), f2, strlen(f2), &mine, &r);
    CHECK(r.nremoved == 2 && r.nadded == 2 && r.nrestored == 0 && has(r.file, "Rule: send the report at 9") && !has(r.file, "at 8"));
    yc_mem_result_free(&r);
    yc_mem_reconcile(r2, strlen(r2), f2, strlen(f2), &auto_turn, &r);
    CHECK(r.nrestored == 1 && r.npending == 1 && r.nremoved == 1 && r.nadded == 1);   /* the fact's edit kept (marked), the rule's not */
    CHECK(has(r.file, "- Rule: send the report at 8\n") && !has(r.file, "at 9") && has(r.file, "ycode now \xc2\xb7 from:"));
    yc_mem_result_free(&r);

    /* nothing changed: nothing to write; no record yet: the file as it is */
    yc_mem_reconcile(r2, strlen(r2), r2, strlen(r2), &auto_turn, &r);
    CHECK(!r.file && !r.nadded && !r.nrestored);
    yc_mem_result_free(&r);
    yc_mem_reconcile(NULL, 0, f2, strlen(f2), &auto_turn, &r);
    CHECK(!r.file);
    yc_mem_result_free(&r);
    /* a lost line whose neighbour went too: after the one before them both */
    const char *r3 = "- Fact: a\n- Fact: b\n- Fact: c\n- Fact: d\n";
    const char *f3 = "- Fact: a\n- Fact: d\n";
    yc_mem_reconcile(r3, strlen(r3), f3, strlen(f3), &mine, &r);
    CHECK(r.file && !strcmp(r.file, r3));
    yc_mem_result_free(&r);

    /* M4: a line a tidy-up took out, written back in a turn not the owner's: archived, not in the file */
    yc_mem_turn guarded = { false, "automation Morning", "2026-12-02", "\nfact: the team is 5 people\n" };
    yc_mem_reconcile(rec, strlen(rec), file, strlen(file), &guarded, &r);
    CHECK(r.narchived == 1 && has(r.archived.p, "the team is 5 people") && !has(r.file, "5 people") && r.nadded == 0);
    yc_mem_result_free(&r);
    /* forget: a fact by its words; a rule only when the owner may; two that match: neither */
    int why = -1;
    char *g = yc_mem_forget(rec, strlen(rec), "deploys go through CI", false, &why);
    CHECK(g && why == 0 && !has(g, "deploys") && has(g, "weekends"));
    free(g);
    g = yc_mem_forget(rec, strlen(rec), "no reports on weekends", false, &why);
    CHECK(!g && why == 2);
    g = yc_mem_forget(rec, strlen(rec), "Rule: no reports on weekends", true, &why);
    CHECK(g && why == 0 && !has(g, "weekends"));
    free(g);
    g = yc_mem_forget(r3, strlen(r3), "fact", true, &why);
    CHECK(!g && why == 3);
    /* add, replace, undo */
    char *line = yc_mem_line(YC_MEM_LESSON, "ci", "flaky tests: run twice", "2026-12-02", NULL);
    CHECK(line && !strcmp(line, "- 2026-12-02 Lesson(ci): flaky tests: run twice"));
    CHECK(!yc_mem_line(YC_MEM_FACT, NULL, "two\nlines", NULL, NULL) && !yc_mem_line(YC_MEM_FACT, "a(b)", "x", NULL, NULL) && !yc_mem_line(YC_MEM_FACT, NULL, "  ", NULL, NULL));
    char *a = yc_mem_add(rec, strlen(rec), line);
    CHECK(a && has(a, "CI\n- 2026-12-02 Lesson(ci)"));
    CHECK(!yc_mem_add(a, strlen(a), line));   /* there already */
    char *u = yc_mem_undo(a, strlen(a), "- 2026-12-02 Lesson(ci): flaky tests: run twice\n", "- Fact: gone once\n");
    CHECK(u && !has(u, "Lesson") && has(u, "- Fact: gone once\n"));
    free(u); free(a); free(line);
    /* M4: the numbered lines (the owner's marked), the answer's operations checked */
    yc_buf shown = { 0 }, keys = { 0 };
    int count = 0;
    yc_mem_tidy_list(rec, strlen(rec), &shown, &keys, &count);
    CHECK(count == 2 && has(shown.p, "* 1. Rule: no reports on weekends\n2. Fact: deploys go through CI\n") && has(keys.p, "fact: deploys go through ci\n"));
    int drop[8], ndrop = 0, nadd = 0;
    yc_buf adds = { 0 };
    const char *ans = "Here: ```json\n{\"drop\": [2, 2, 9, \"x\"], \"add\": [\"Fact: one\", \"Rule: sneaky\", \"never do it\", \"Lesson(ci): two\"]}\n```";
    CHECK(yc_mem_tidy_ops(ans, strlen(ans), count, drop, &ndrop, &adds, &nadd, "2026-12-02") && ndrop == 1 && drop[0] == 2 && nadd == 2);
    CHECK(has(adds.p, "- 2026-12-02 Fact: one\n") && has(adds.p, "Lesson(ci): two") && !has(adds.p, "sneaky") && !has(adds.p, "never"));
    CHECK(!yc_mem_tidy_ops("no json here", 12, count, drop, &ndrop, &adds, &nadd, NULL));
    yc_buf_free(&shown); yc_buf_free(&keys); yc_buf_free(&adds);
    char *rp = yc_mem_replace(rec, strlen(rec), "fact: deploys go through ci", "- Fact: deploys go through CI and review");
    CHECK(rp && has(rp, "and review"));
    free(rp);
}
