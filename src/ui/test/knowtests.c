/* What a conversation's session was told of itself, over its sleep (core/agent/knows.h): tests/run.sh runs BOTWAKE and KNOWSCODEX; KNOWSREAL by hand, with a real agent
 * (docs/testing.md). As the others': a variable YCODE_SELFTEST_<NAME> each, a step a frame. */
#include "ui/ui_internal.h"
#include "ui/test/bottests.h"
#include "ui/test/selftest.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void save_role(const char *id, const char *name, const char *agent, const char *background) {
    yc_msg *m = yc_msg_new(CMD_ROLE);
    m->i1 = YC_ROLE_SET;
    m->blob = yb_printf("{\"id\":\"%s\",\"name\":\"%s\",\"agent\":\"%s\",\"background\":\"%s\"}", id, name, agent, background);
    m->nblob = strlen(m->blob);
    yc_core_send(m);
}

/* BOTWAKE (after BOTDELTA, in its data folder; mock Claude, whose session has the system prompt it began with whatever a later start gives it, as the real one's): a bot whose
 * conversation sleeps, over an end of the app. Its owner changes who it is and adds to its memory; the next message brings both, only what is new, and the one
 * after it nothing */
static bool wake_test(void) {
    static int phase, told, once, quiet;
    static double at;
    const ui_bot *bot = bot_named("Keeper");
    ui_thread *t = bot ? model_thread(bot->home_thread) : NULL;
    if (!at) at = yb_now();
    char *path = yb_printf("%s/mock-claude-prompt.txt", getenv("YCODE_DATA_DIR"));
    size_t n = 0;
    char *prompt = phase >= 3 ? yb_fs_read(path, 1 << 20, &n) : NULL;   /* the last message it got, whole */
    free(path);
    switch (phase) {
    case 0: {
        if (STILL_WAITING(!t || !model_project(bot->project), at, 20)) goto out;
        if (!t) { phase = 9; break; }
        look_at(t);
        static const char text[] = "- Fact: SEED-FACT one\n- Fact: DELTA-FACT two\n- Fact: OWN-FACT three\n- Fact: SLEEP-FACT four\n";
        ui_cmd(CMD_SAVE_FILE, 0, model_project(bot->project)->root, "MEMORY.md", text, (int)strlen(text), 0);
        char id[40];
        yb_snprintf(id, sizeof id, "bot:%lld", (long long)bot->id);
        save_role(id, "Keeper", "mock-claude", "You keep notes, VERSE-MARK: in verse.");
        phase = 1; break;
    }
    case 1: {   /* (its record has it: the save is done) */
        char *rec = yb_printf("%s/bots/memory/%lld.md", getenv("YCODE_DATA_DIR"), (long long)bot->id), *s = yb_fs_read(rec, 1 << 20, &n);
        const bool got = s && strstr(s, "SLEEP-FACT");
        free(rec); free(s);
        if (STILL_WAITING(!got, at, 10)) goto out;
        ui_cmd(CMD_PROMPT, 0, t->id, "after the sleep", NULL, 0, 0);
        phase = 3; break;
    }
    case 3: {
        if (STILL_WAITING(!prompt || !strstr(prompt, "after the sleep") || ui_thread_busy(t), at, 30)) goto out;
        const char *who = prompt ? strstr(prompt, "[ycode: your owner changed who you are.") : NULL, *mem = who ? strstr(who, "]\n\n[ycode: your MEMORY.md changed") : NULL;
        told = who == prompt && mem && strstr(who, "VERSE-MARK") && strstr(who, "VERSE-MARK") < mem && strstr(mem, "Added:\n- Fact: SLEEP-FACT four\n]\n\nafter the sleep");
        once = told && !strstr(prompt, "SEED-FACT") && !strstr(prompt, "OWN-FACT") && !strstr(prompt, "the rules of your folder");
        if (!told || !once) fprintf(stderr, "selftest: botwake was told: %.*s\n", (int)yb_utf8_cut(prompt ? prompt : "", prompt ? strlen(prompt) : 0, 1500), prompt ? prompt : "");
        ui_cmd(CMD_PROMPT, 0, t->id, "and again", NULL, 0, 0);
        phase = 4; break;
    }
    case 4:
        if (STILL_WAITING(!prompt || !strstr(prompt, "and again") || ui_thread_busy(t), at, 30)) goto out;
        quiet = prompt && !strncmp(prompt, "and again", 9);
        phase = 9; break;
    default:
        fprintf(stderr, "selftest: botwake told=%d once=%d quiet=%d\n", told, once, quiet);
        selftest_done("YCODE_SELFTEST_BOTWAKE");
        goto out;
    }
    at = yb_now();
out:
    free(prompt);
    return true;
}

/* KNOWSREAL (YCODE_AGENT claude-code or codex-cli, YCODE_HIBERNATE_SECONDS=3; the cheapest model, four turns): a role whose background has a code word; the word is changed
 * while its conversation sleeps. Asked for it: the new one, though its session began with the old; and still once it is compacted */
static bool real_test(void) {
    static int phase, first, slept, packed;
    static int64_t project;
    static double at;
    static const char WORD[] = "The code word of this conversation is %s. When asked for the code word, answer with it and nothing else.", ASK[] = "What is the code word now, by your instructions?";
    ui_thread *t = project ? titled(project, "code word") : NULL;
    const bool rests = t && !ui_thread_busy(t);
    char word[200];
    int answers = 0, packs = 0;
    const char *last = "";
    for (int i = 0; t && i < t->nitems; i++) {
        if (t->items[i].kind == IT_TEXT && t->items[i].text.len) { answers++; last = t->items[i].text.p; }
        packs += t->items[i].kind == IT_COMPACT && t->items[i].status == TS_DONE;
    }
    switch (phase) {
    case 0: {
        for (int i = 0; i < M.nprojects && !project; i++) if (!M.projects[i].bot) project = M.projects[i].id;
        if (!project) return true;
        yb_snprintf(word, sizeof word, WORD, "MANGO");
        save_role("knows-real", "Speller", getenv("YCODE_AGENT"), word);
        char *options = selftest_real_options();
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = project;
        m->s1 = yb_strdup(getenv("YCODE_AGENT"));
        m->s2 = yb_strdup(ASK);
        m->s4 = yb_printf("{\"role\":\"knows-real\",%s", options + 1);
        free(options);
        yc_core_send(m);
        phase = 1; break;
    }
    case 1:
        look_at(t);
        if (STILL_WAITING(!rests || answers < 1, at, 90)) return true;
        first = strstr(last, "MANGO") != NULL;
        phase = 2; break;
    case 2:   /* (asleep by then) */
        if (yb_now() - at < 8) return true;
        yb_snprintf(word, sizeof word, WORD, "PAPAYA");
        save_role("knows-real", "Speller", getenv("YCODE_AGENT"), word);
        ui_cmd(CMD_PROMPT, 0, t->id, ASK, NULL, 0, 0);
        phase = 3; break;
    case 3:
        if (STILL_WAITING(!rests || answers < 2, at, 90)) return true;
        slept = strstr(last, "PAPAYA") && !strstr(last, "MANGO");
        fprintf(stderr, "selftest: knowsreal after its sleep: %.80s\n", last);
        ui_cmd(CMD_PROMPT, 0, t->id, "/compact", NULL, 0, 0);
        phase = 4; break;
    case 4:
        if (STILL_WAITING(!rests || packs < 1, at, 120)) return true;
        answers = 0;
        ui_cmd(CMD_PROMPT, 0, t->id, ASK, NULL, 0, 0);
        phase = 5; break;
    case 5:
        if (yb_now() - at < 1 || STILL_WAITING(!rests, at, 90)) return true;
        packed = strstr(last, "PAPAYA") && !strstr(last, "MANGO");
        fprintf(stderr, "selftest: knowsreal once compacted: %.80s\n", last);
        phase = 9; break;
    default:
        fprintf(stderr, "selftest: knowsreal first=%d slept=%d packed=%d\n", first, slept, packed);
        selftest_done("YCODE_SELFTEST_KNOWSREAL");
        return true;
    }
    at = yb_now();
    return true;
}

static char *data_text(const char *name) {   /* a file of the data folder, NULL none */
    char *path = yb_printf("%s/%s", getenv("YCODE_DATA_DIR"), name);
    size_t n = 0;
    char *s = yb_fs_read(path, 1 << 20, &n);
    free(path);
    return s;
}

/* KNOWSCODEX (mock-codex): a role changed under a conversation whose Codex runs. What is new goes into its thread as the developer's words before the turn, the message as it was
 * written; an older Codex, which cannot take that, has it in front of the message */
static bool codex_test(void) {
    static int phase, began, instructed, once, older;
    static int64_t project;
    static double at;
    ui_thread *t = project ? titled(project, "First, hello") : NULL;
    const bool rests = t && !ui_thread_busy(t);
    char *prompt = phase ? data_text("mock-codex-prompt.txt") : NULL, *put = phase ? data_text("mock-codex-injected") : NULL;
    switch (phase) {
    case 0: {
        for (int i = 0; i < M.nprojects && !project; i++) if (!M.projects[i].bot) project = M.projects[i].id;
        if (!project) return true;
        save_role("knows-codex", "Changing", "mock-codex", "PART-ONE");
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = project;
        m->s1 = yb_strdup("mock-codex");
        m->s2 = yb_strdup("First, hello");
        m->s4 = yb_strdup("{\"role\":\"knows-codex\"}");
        yc_core_send(m);
        phase = 1; break;
    }
    case 1:
        look_at(t);
        if (STILL_WAITING(!rests || t->turns < 1, at, 20)) goto out;
        began = prompt && !strcmp(prompt, "First, hello") && !put;
        save_role("knows-codex", "Changing", "mock-codex", "PART-TWO");
        if (t) ui_cmd(CMD_PROMPT, 0, t->id, "Then, again", NULL, 0, 0);
        phase = 2; break;
    case 2:
        if (STILL_WAITING(!rests || t->turns < 2, at, 20)) goto out;
        instructed = prompt && !strcmp(prompt, "Then, again") && put && !strncmp(put, "developer: Your instructions for this conversation were changed.", 64) && strstr(put, "\n\nPART-TWO\n") && !strstr(put, "ycode");
        if (!instructed) fprintf(stderr, "selftest: knowscodex had: %s\n--- put in: %s\n", prompt ? prompt : "nothing", put ? put : "nothing");
        if (t) ui_cmd(CMD_PROMPT, 0, t->id, "Nothing new", NULL, 0, 0);
        phase = 3; break;
    case 3:
        if (STILL_WAITING(!rests || t->turns < 3, at, 20)) goto out;
        once = prompt && !strcmp(prompt, "Nothing new") && put && !strstr(put + 1, "developer: ");
        data_file("mock-codex-old", "");
        save_role("knows-codex", "Changing", "mock-codex", "PART-THREE");
        if (t) ui_cmd(CMD_PROMPT, 0, t->id, "And last", NULL, 0, 0);
        phase = 4; break;
    case 4:
        if (STILL_WAITING(!rests || t->turns < 4, at, 20)) goto out;
        older = prompt && !strncmp(prompt, "[From ycode: Your instructions for this conversation were changed.", 66) && strstr(prompt, "\n\nPART-THREE]\n\nAnd last") && put && !strstr(put, "PART-THREE");
        phase = 9; break;
    default:
        fprintf(stderr, "selftest: knowscodex began=%d instructed=%d once=%d older=%d\n", began, instructed, once, older);
        selftest_done("YCODE_SELFTEST_KNOWSCODEX");
        goto out;
    }
    at = yb_now();
out:
    free(prompt);
    free(put);
    return true;
}

bool selftest_knows(void) {
    if (getenv("YCODE_SELFTEST_KNOWSCODEX")) return codex_test();
    if (getenv("YCODE_SELFTEST_BOTWAKE")) return wake_test();
    if (getenv("YCODE_SELFTEST_KNOWSREAL")) return real_test();
    return false;
}
