/* BOTMOVE (plan 29 BR6; tests/run.sh, with a fake ssh to a data folder of its own): a bot with a memory, notes, skills and automations
 * moved to another computer and back: each what it should have there, its automations off, the first one paused; a new one made
 * there from the dialog here. Its files are looked at directly: both data folders are this test's (YCODE_TEST_REMOTE_DATA). */
#include "ui/ui_internal.h"
#include "ui/env.h"
#include "ui/test/bottests.h"
#include "ui/test/selftest.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { AT_DONE = 5 };   /* botmove.c's MV_DONE */

static bool file_is(const char *dir, const char *rel, const char *data, size_t n) {   /* exactly that; data NULL: not there */
    char *p = yb_printf("%s/%s", dir, rel);
    size_t got = 0;
    char *text = yb_fs_read(p, 1 << 20, &got);
    bool ok = data ? text && got == n && !memcmp(text, data, n) : !yb_fs_exists(p);
    free(text); free(p);
    return ok;
}

static void put(const char *dir, const char *rel, const char *data, size_t n) {
    char *p = yb_printf("%s/%s", dir, rel);
    char *cut = strrchr(p, '/');
    *cut = 0;
    yb_fs_mkdirs(p, YB_FS_SHARED, NULL);
    *cut = '/';
    yb_fs_write_atomic(p, data, n, YB_FS_FILE_SHARED, NULL);
    free(p);
}

static void auto_new(int64_t bot, const char *fields) {
    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
    m->s1 = yb_printf("{\"bot\":%lld,%s}", (long long)bot, fields);
    yc_core_send(m);
}

#define MD "---\nname: weekly\ndescription: How weekly is done\n---\nBe short.\n"
#define INSTALLED "---\nname: given\ndescription: From its owner\n---\nAs it says.\n"
static const char RAW[] = "\x00\xff\x01raw\x80";

/* its memory, its notes, its two skills: all there; nothing that stays behind is */
static bool arrived(const ui_bot *b, const char *data) {
    char *roles = yb_printf("%s/roles/bot_%lld", data, (long long)b->id);
    bool ok = file_is(b->folder, "MEMORY.md", "- 2026-12-02 Rule: be kind\n", 27) && file_is(b->folder, "memory/notes/a.md", "a note\n", 7) && file_is(b->folder, "memory/raw", RAW, sizeof RAW - 1) &&
              file_is(b->folder, "skills/weekly/SKILL.md", MD, sizeof MD - 1) && file_is(roles, "skills-off/weekly/SKILL.md", MD, sizeof MD - 1) && file_is(roles, "skills/weekly", NULL, 0) &&
              file_is(roles, "skills/given/SKILL.md", INSTALLED, sizeof INSTALLED - 1) &&
              file_is(b->folder, "opencode.json", NULL, 0) && file_is(b->folder, "inbox", NULL, 0) && file_is(b->folder, "memory/.hidden", NULL, 0);
    free(roles);
    return ok;
}

static int64_t page_of(void) {   /* the bot whose page is before the user, 0 none */
    const ui_bot *b = ui_bot_page_bot(ui_shown_thread());
    return b ? b->id : 0;
}

bool selftest_bot_move(void) {
    static int phase, went, off, first_paused, agent, opened, back, home_paused, there_paused, lives, kept;
    static int64_t bid, made;
    static double at;
    static char env[24];
    static const char *data, *rdata;
    int step, autos, left;
    int64_t id;
    bool paused;
    ui_bot_move_test_state(&step, &id, &autos, &left, &paused);
    const ui_bot *b = bot_named("Mover");
#define WAIT(cond, secs) if (STILL_WAITING(cond, at, secs)) return true
    switch (phase) {
    case 0:
        data = getenv("YCODE_DATA_DIR"); rdata = getenv("YCODE_TEST_REMOTE_DATA");
        ui_bot_test_create("Mover", "mock-claude", "You carry things.");
        ui_env_add("lab", "fake-host", false);
        phase = 1; break;
    case 1: {
        WAIT(!b || b->project <= 0 || !model_project(b->project) || !M.nenvs, 20);
        if (!b || !M.nenvs) { phase = 99; break; }
        bid = b->id;
        yb_snprintf(env, sizeof env, "%s", M.envs[0].id);
        put(b->folder, "MEMORY.md", "- 2026-12-02 Rule: be kind\n", 27);
        put(b->folder, "memory/notes/a.md", "a note\n", 7);
        put(b->folder, "memory/raw", RAW, sizeof RAW - 1);
        put(b->folder, "memory/.hidden", "x", 1);
        put(b->folder, "opencode.json", "{}", 2);
        put(b->folder, "inbox/sent.txt", "x", 1);
        put(b->folder, "skills/weekly/SKILL.md", MD, sizeof MD - 1);
        char *roles = yb_printf("%s/roles/bot_%lld", data, (long long)bid);
        put(roles, "skills/given/SKILL.md", INSTALLED, sizeof INSTALLED - 1);
        free(roles);
        auto_new(bid, "\"name\":\"daily\",\"schedule\":\"0 9 29 2 *\",\"prompt\":\"look\"");
        auto_new(bid, "\"name\":\"log\",\"watch\":\"sleep 1000\",\"match\":\"x\",\"prompt\":\"look\"");
        ask_home(b->project, "mock-claude", "hello", true);   /* (before a turn what its owner wrote by hand is taken) */
        phase = 2; break;
    }
    case 2: {
        const ui_thread *t = b ? model_thread(b->home_thread) : NULL;
        char *roles = yb_printf("%s/roles/bot_%lld", data, (long long)bid);
        bool live = file_is(roles, "skills/weekly/SKILL.md", MD, sizeof MD - 1);
        free(roles);
        WAIT(!t || !t->turn_count || ui_thread_busy(t) || !live || !b->next_min, 30);
        yc_msg *m = yc_msg_new(CMD_BOT_SKILL);
        m->ver = (uint64_t)bid;
        m->i1 = YC_BSKCMD_OFF;
        m->s1 = yb_strdup("weekly");
        yc_core_send(m);
        ui_bot_settings_open(bid);
        ui_bot_settings_test_bottom();
        phase = 3; break;
    }
    case 3:
        if (yb_now() - at < 1.2) return true;
        selftest_shot("botmove-settings");
        phase = 4; break;
    case 4:
        if (selftest_shooting()) return true;
        ui_bot_move_ask(bid);
        phase = 5; break;
    case 5:
        if (yb_now() - at < 0.6) return true;
        selftest_shot("botmove-ask");
        phase = 6; break;
    case 6:
        if (selftest_shooting()) return true;
        ui_bot_move_test_close(false);
        ui_bot_move_test(bid, env);
        phase = 7; break;
    case 7:
        WAIT(step != AT_DONE, 60);
        made = id;
        b = model_bot(made);
        if (step != AT_DONE || !b) { fprintf(stderr, "selftest: botmove stopped at step %d: %s\n", step, M.toast_text ? M.toast_text : "-"); phase = 99; break; }
        WAIT(!arrived(b, rdata), 10);
        went = !strcmp(M.env, env) && b->name && !strcmp(b->name, "Mover") && !strncmp(b->folder, rdata, strlen(rdata)) && arrived(b, rdata);
        off = autos == 2 && b->next_min == 0 && !b->paused && left == 0;
        first_paused = paused;
        agent = b->agent && !strcmp(b->agent, "mock");   /* (not known there: another, said so) */
        phase = 8; break;
    case 8:
        if (yb_now() - at < 0.6) return true;
        selftest_shot("botmove-done");
        phase = 9; break;
    case 9:
        if (selftest_shooting()) return true;
        ui_bot_move_test_close(true);
        phase = 10; break;
    case 10: {
        if (yb_now() - at < 2) return true;
        int shown = 0, runs = 0, last = 0;
        opened = page_of() == made && ui_bot_test_automations(made, &shown, &runs, &last) && shown == 2;
        off = off && !ui_bot_test_auto_on(made, 0) && !ui_bot_test_auto_on(made, 1);   /* (the page: not what this computer's bot of the same id has) */
        selftest_shot("botmove-there");
        phase = 11; break;
    }
    case 11:
        if (selftest_shooting()) return true;
        ui_bot_move_test(made, "");
        phase = 12; break;
    case 12:   /* back: beside the first, under another name; made here while the window is there */
        WAIT(step != AT_DONE, 60);
        WAIT(!model_bot(made) || !model_bot(made)->paused, 5);
        there_paused = !strcmp(M.env, env) && model_bot(made) && model_bot(made)->paused;
        ui_bot_move_test_close(true);
        phase = 13; break;
    case 13: {
        const ui_bot *two = bot_named("Mover 2");
        WAIT(M.env[0] || !ui_env_ready() || !two || page_of() != two->id || !arrived(two, data) || !b, 20);   /* (its files come after its row) */
        back = two && two->project > 0 && !two->paused && !strncmp(two->folder, data, strlen(data)) && arrived(two, data) && page_of() == two->id;
        home_paused = b && b->paused && b->id == bid;
        if (!back) fprintf(stderr, "selftest: botmove back: env=\"%s\" ready=%d two=%d project=%lld paused=%d arrived=%d page=%lld selected=%lld project shown=%lld\n", M.env, ui_env_ready(), two != NULL,
                           two ? (long long)two->project : 0, two && two->paused, two && arrived(two, data), (long long)page_of(), (long long)M.selected, (long long)M.current_project);
        ui_new_bot();
        ui_bot_test_fill("Fresh", "mock", "Made from afar.");
        phase = 14; break;
    }
    case 14:
        if (yb_now() - at < 0.6) return true;
        selftest_shot("botmove-lives");
        phase = 15; break;
    case 15:
        if (selftest_shooting()) return true;
        ui_bot_test_close();
        ui_bot_lives_go(env);
        phase = 16; break;
    case 16:
        WAIT(!ui_bot_test_open("Fresh", "Made from afar."), 30);
        kept = !strcmp(M.env, env) && ui_bot_test_open("Fresh", "Made from afar.");
        if (yb_now() - at < 0.8) return true;
        ui_bot_test_fill("Fresh", "mock", "Made from afar.");
        ui_bot_test_go();
        phase = 17; break;
    case 17: {
        const ui_bot *f = bot_named("Fresh");
        WAIT(!f || f->project <= 0, 20);
        lives = f && f->project > 0 && !strncmp(f->folder, rdata, strlen(rdata));
        phase = 99; break;
    }
    default:
        fprintf(stderr, "selftest: botmove went=%d off=%d paused=%d agent=%d opened=%d there_paused=%d back=%d home_paused=%d kept=%d lives=%d\n", went, off, first_paused, agent, opened, there_paused, back,
                home_paused, kept, lives);
        selftest_done("YCODE_SELFTEST_BOTMOVE");
        return true;
    }
#undef WAIT
    at = yb_now();
    return true;
}
