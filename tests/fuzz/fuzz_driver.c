/* The agent drivers (drv_acp.c, drv_claude.c, drv_codex.c, drv_pi.c) and the core state
 * they drive, fed an agent's output from the input. Nothing is spawned: the
 * transport is fake_rpc.c and the agents' command is never run.
 *
 * Input: byte 0 picks the driver (0xF0 and up: pi's, else one of the first three by its remainder), byte 1 the user actions; the rest is the
 * agent's stdout, in up to four parts separated by "\n--\n". After each part
 * the next two bits of byte 1 say what the user does: answer the open
 * permission prompts, stop, change a config option, or send another message. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/lanes.h"
#include "rpc/jsonl.h"
#include "core/store.h"
#include "fake_rpc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern yc_queue *yc_core_out;

static const char *AGENTS = "[{\"id\":\"fz-acp\",\"name\":\"A\",\"command\":\"/bin/sh\",\"driver\":\"acp\"},"
                            "{\"id\":\"fz-claude\",\"name\":\"C\",\"command\":\"/bin/sh\",\"driver\":\"claude\"},"
                            "{\"id\":\"fz-codex\",\"name\":\"X\",\"command\":\"/bin/sh\",\"driver\":\"codex\"},"
                            "{\"id\":\"fz-pi\",\"name\":\"P\",\"command\":\"/bin/sh\",\"driver\":\"pi\"}]";

static void init_once(void) {
    static int done;
    if (done++) return;
    char dir[] = "/tmp/ycode-fuzz-XXXXXX";
    if (!mkdtemp(dir)) abort();
    CORE.data_dir = yb_strdup(dir);
    yc_yahost_install();   /* the drivers are YAgent's: what the core gives them (missing 12-21..23: every input crashed) */
    char *path = yb_printf("%s/agents.json", dir);
    FILE *f = fopen(path, "w");
    fputs(AGENTS, f);
    fclose(f);
    free(path);
    yc_core_out = yc_queue_new();
    uv_loop_init(&CORE.loop);
    yc_core_sched_init(&CORE.loop);   /* the jobs a turn starts go through the lanes */
    yc_res_init();
    if (!yc_store_open(":memory:")) abort();
    yc_yahost_install();   /* YAgent's drivers: what the core gives them (core.c does it at the start) */
    yc_agents_load();
    yc_project *p = calloc(1, sizeof *p);
    p->name = yb_strdup("fuzz");
    p->path = yb_strdup(dir);   /* not a git repository: checkpoints fail quickly */
    p->id = yc_store_add_project(p->name, p->path);
    CORE.projects = p;
}

static void deliver(void *u, yyjson_val *obj) { (void)u; fake_rpc_deliver(obj); }

static void command(int kind, yc_thread *t, int seq, const char *s1, const char *s2) {
    yc_msg *m = yc_msg_new(kind);
    m->thread = t->id;
    m->project = t->project;
    m->seq = seq;
    m->s1 = yb_strdup(s1);
    m->s2 = yb_strdup(s2);
    yc_core_handle(m);
    yc_msg_free(m);
}

/* what cmd_prompt does, without its checkpoint job */
static void prompt(yc_thread *t, const char *text) {
    if (t->status == TH_RUNNING || t->status == TH_STARTING) {   /* running: steered in, when the driver can (batch 15 AM5) */
        if (t->drv && t->driver->steer) t->driver->steer(t, text, NULL);
        return;
    }
    yc_item *u = yc_item_new(t, IT_USER);
    yb_buf_puts(&u->text, text);
    yc_item_emit(t, u);
    t->text_seq = t->thought_seq = t->plan_seq = -1;
    t->turn++;
    yc_set_status(t, TH_STARTING);
    t->driver->prompt(t, text, NULL);
}

/* the first option of the first open permission prompt */
static void answer(yc_thread *t) {
    for (int i = 0; i < t->nitems; i++) {
        yc_item *it = &t->items[i];
        if (it->kind != IT_PERMISSION || it->resolved) continue;
        yyjson_doc *d = it->input ? yyjson_read(it->input, strlen(it->input), 0) : NULL;
        const char *opt = ya_jstr(yyjson_arr_get_first(yyjson_doc_get_root(d)), "optionId");
        char *id = yb_strdup(opt ? opt : "allow");
        if (it->text.len > 3 && !strncmp(it->text.p, "{\"" YC_QUESTIONS_KEY, 4 + 4)) {   /* questions: the form's answer, its first question's */
            yyjson_doc *fd = yyjson_read(it->text.p, it->text.len, 0);
            const char *qid = ya_jstr(yyjson_arr_get_first(yyjson_obj_get(yyjson_doc_get_root(fd), YC_QUESTIONS_KEY)), "id");
            free(id);
            id = yb_printf("answers:{\"%s\":[\"a\",\"b\"],\"x\":\"y\",\"n\":3}", qid ? qid : "q");
            yyjson_doc_free(fd);
        }
        yyjson_doc_free(d);
        command(CMD_PERMISSION, t, it->seq, id, NULL);
        free(id);
        return;
    }
}

/* every option the driver reported set to its last choice: the mode, the model, the thinking level,
 * the speed, each through its own path in the driver */
static void set_config(yc_thread *t) {
    yyjson_doc *d = t->config_json ? yyjson_read(t->config_json, strlen(t->config_json), 0) : NULL;
    size_t i, n;
    yyjson_val *opt;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, opt) {
        yyjson_val *choice = yyjson_arr_get_last(yyjson_obj_get(opt, "options"));
        if (ya_jstr(opt, "id") && ya_jstr(choice, "value")) command(CMD_SET_CONFIG, t, 0, ya_jstr(opt, "id"), ya_jstr(choice, "value"));
    }
    yyjson_doc_free(d);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    init_once();
    if (size < 2) return 0;
    static const char *ids[] = { "fz-acp", "fz-claude", "fz-codex" };
    const char *agent = data[0] >= 0xF0 ? "fz-pi" : ids[data[0] % 3];   /* (pi added after the corpus: its own range) */
    yc_thread *t = yc_thread_alloc(yc_store_add_thread(CORE.projects->id, "New thread", agent), CORE.projects->id);
    t->agent = yb_strdup(agent);
    t->title = yb_strdup("New thread");
    t->driver = yc_agent_find(t->agent)->driver;
    t->next = CORE.threads;
    CORE.threads = t;
    prompt(t, "hello");

    unsigned actions = data[1];
    ya_jsonl j = { .on_object = deliver };
    const char *s = (const char *)data + 2, *end = (const char *)data + size;
    for (int part = 0; part < 4 && s <= end; part++) {
        const char *sep = NULL;
        for (const char *p = s; p + 4 <= end && !sep; p++) if (!memcmp(p, "\n--\n", 4)) sep = p;
        const char *stop = sep ? sep + 1 : end;
        ya_jsonl_feed(&j, s, (size_t)(stop - s));
        switch ((actions >> (part * 2)) & 3) {
        case 0: answer(t); break;
        case 1: command(CMD_CANCEL, t, 0, NULL, NULL); break;
        case 2: set_config(t); break;
        case 3: prompt(t, "again"); break;
        }
        if (!sep) break;
        s = sep + 4;
    }
    ya_jsonl_free(&j);
    uv_run(&CORE.loop, UV_RUN_DEFAULT);   /* checkpoint jobs the turn started */
    yc_flush_all();
    /* the catalog the agent's output made (catalog.c): the options worked out from it for a draft, for this thread, and
     * for a model of the input's own (the last part's first line), then written as it is kept */
    char *o1 = yc_catalog_options(agent, NULL, NULL, 0), *o2 = yc_catalog_options(agent, NULL, t, 0);
    char model[64];
    size_t mn = (size_t)(end - s) < sizeof model - 1 ? (size_t)(end - s) : sizeof model - 1;
    memcpy(model, s, mn);
    model[mn] = 0;
    model[strcspn(model, "\n")] = 0;
    char *o3 = yc_catalog_options(agent, model, t, 0);
    free(o1); free(o2); free(o3);
    yc_catalog_flush();

    CORE.threads = t->next;
    yc_store_delete_thread(t->id);
    yc_thread_free(t);
    fake_rpc_exit_all();
    for (yc_msg *m = yc_queue_take_all(yc_core_out), *n; m; m = n) { n = m->next; yc_msg_free(m); }
    return 0;
}
