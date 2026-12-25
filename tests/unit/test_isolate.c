/* Accounts of one CLI kept apart (core/agent/isolate.c, plan 28). */
#include "unit.h"
#include "core/agent/isolate.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *at(const char *dir, const char *name) { return yb_printf("%s/%s", dir, name); }
static void put(const char *dir, const char *name, const char *text) {
    char *p = at(dir, name);
    CHECK(yb_fs_write_atomic(p, text, strlen(text), YB_FS_FILE_PRIVATE, NULL));
    free(p);
}
static bool holds(const char *dir, const char *name, const char *text) {
    char *p = at(dir, name), *got = yb_fs_read(p, 4096, NULL);
    bool is = got && !strcmp(got, text);
    free(p);
    free(got);
    return is;
}

/* AC2: an account reads the global instructions, and nothing of its own is written over */
static void instructions(const char *work) {
    char *global = at(work, "global"), *acc = at(work, "acc"), *own = at(work, "own"), *rules = at(work, "global/rules");
    const char *all[] = { global, acc, own };
    for (int i = 0; i < 3; i++) CHECK(yb_fs_mkdirs(all[i], YB_FS_PRIVATE, NULL));
    CHECK(!yc_claude_instructions_missing(acc, global));   /* there are none to read */
    put(global, "CLAUDE.md", "be brief");
    CHECK(yb_fs_mkdirs(rules, YB_FS_PRIVATE, NULL));
    put(rules, "r.md", "a rule");
    CHECK(yc_claude_instructions_missing(acc, global));
    CHECK(!yc_claude_instructions_missing(global, global));
    int e = 0;
    CHECK(yc_claude_instructions_link(acc, global, &e) && !e);
    CHECK(holds(acc, "CLAUDE.md", "@~/.claude/CLAUDE.md\n") && holds(acc, "rules/r.md", "a rule"));
    CHECK(!yc_claude_instructions_missing(acc, global));
    CHECK(yc_claude_instructions_link(acc, global, &e));   /* again: nothing to do */
    put(own, "CLAUDE.md", "its own");
    CHECK(!yc_claude_instructions_missing(own, global));
    CHECK(yc_claude_instructions_link(own, global, &e) && holds(own, "CLAUDE.md", "its own"));
    CHECK(yc_claude_instructions_link(global, global, &e) && holds(global, "CLAUDE.md", "be brief"));   /* the folder itself: no import of itself */
    char *gone = at(work, "gone/deeper");
    e = 0;
    CHECK(!yc_claude_instructions_link(gone, global, &e) && e);   /* a folder that is not there: said */
    free(gone); free(global); free(acc); free(own); free(rules);
}

void test_isolate(void) {
    char buf[256], *work = unit_tmpdir(buf, sizeof buf, "ycode-isolate");
    CHECK(work != NULL);
    if (!work) return;
    instructions(work);
    unit_rmtree(work);
}
