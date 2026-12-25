/* A bot's page (docs/design/bot/assistant.md BT8): RK_BOT_HOME puts together what the store has of it (its automations, what it asks,
 * its memory lines waiting, what went on lately) and what only the loop knows: which of its threads wait for its owner and which
 * work. Its threads: its own conversations, and what they sent out, in whatever project. The page draws a thread from the
 * window's own list (EV_THREAD, EV_SUMMARY), so only their ids are here. */
#include "core/core_internal.h"
#include "core/bot/look.h"
#include "core/bot/memlines.h"
#include "core/res.h"
#include "core/store.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define THREADS_SHOWN 64   /* ids a list has; past it the rest are left out (the counts in EV_BOT have them all) */
#define DRIVEN_DEEP 16     /* how far up a sent out thread's senders are looked for */

int64_t yc_bot_of_thread(const yc_thread *t) {
    for (int k = 0; t && k < DRIVEN_DEEP; k++) {
        int64_t bot = yc_bot_of_project(t->project);
        if (bot) return bot;
        t = t->driven > 0 ? yc_thread_get(t->driven) : NULL;
    }
    return 0;
}

static bool working(const yc_thread *t) { return t->status == TH_RUNNING || t->status == TH_STARTING; }

int yc_bot_perms_open(int64_t bot) {
    int n = 0;
    for (yc_thread *t = CORE.threads; t; t = t->next) n += t->pending && !t->parent && yc_bot_of_thread(t) == bot;
    return n;
}

/* "project|ids that wait|ids that work" (comma after each), a digit: 1 a look of it is on its way, 2 it has them by itself (look.c) */
char *yc_bot_home_extra(int64_t bot) {
    yb_buf b = { 0 };
    char one[32];
    yb_snprintf(one, sizeof one, "%lld", (long long)yc_bot_project(bot));
    yb_buf_puts(&b, one);
    for (int pass = 0; pass < 2; pass++) {
        yb_buf_puts(&b, "|");
        int n = 0;
        for (yc_thread *t = CORE.threads; t && n < THREADS_SHOWN; t = t->next) {
            if (t->parent || !(pass ? working(t) && !t->pending : t->pending > 0) || yc_bot_of_thread(t) != bot) continue;
            yb_snprintf(one, sizeof one, "%lld,", (long long)t->id);
            yb_buf_puts(&b, one);
            n++;
        }
    }
    yb_snprintf(one, sizeof one, "|%d", (yc_look_going(bot) ? 1 : 0) | (yc_bot_looks(bot) ? 2 : 0));
    yb_buf_puts(&b, one);
    return yb_buf_take(&b);
}

void yc_bot_home_changed(int64_t bot) { yc_res_invalidate((yc_rkey){ RK_BOT_HOME, bot, 0, NULL }); }

/* its threads as RK_BOT_HOME last had them: a summary comes with each step of a turn, the page only with a change of these */
static struct { int64_t bot; char *had; } last[YC_BOTS_MAX];

void yc_bot_summary_changed(const yc_thread *t) {
    int64_t bot = yc_bot_of_thread(t);
    if (!bot) return;
    yc_bot_changed(bot);   /* (what waits counted again) */
    int at = 0;
    for (int i = 0; i < YC_BOTS_MAX; i++) if (last[i].bot == bot || !last[i].bot) { at = i; break; }
    char *now = yc_bot_home_extra(bot);
    if (last[at].bot == bot && last[at].had && !strcmp(last[at].had, now)) { free(now); return; }
    last[at].bot = bot;
    free(last[at].had);
    last[at].had = now;
    yc_bot_home_changed(bot);
}

YC_RES_COMPUTE(yc_res_bot_home) {   /* the DB lane */
    (void)root;
    const char *p1 = extra ? strchr(extra, '|') : NULL, *p2 = p1 ? strchr(p1 + 1, '|') : NULL, *p3 = p2 ? strchr(p2 + 1, '|') : NULL;
    char *json = yc_store_bot_home_json(key.id, extra ? atoll(extra) : 0, n);
    yyjson_doc *sd = json ? yyjson_read(json, *n, 0) : NULL;
    free(json);
    if (!sd) { *err = yb_strdup(YC_T("core-load-failed")); return NULL; }
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_val_mut_copy(d, yyjson_doc_get_root(sd)), *x;
    yyjson_doc_free(sd);
    yyjson_mut_doc_set_root(d, o);
    size_t i, m;
    yyjson_mut_arr_foreach(yyjson_mut_obj_get(o, "memory"), i, m, x) {   /* each line's kind and words, as RK_BOT_MEMORY's */
        const char *line = yyjson_mut_get_str(yyjson_mut_obj_get(x, "line"));
        yc_mem_facts one;
        yc_mem_parse(line, line ? strlen(line) : 0, &one);
        if (one.n) {
            yyjson_mut_obj_add_strncpy(d, x, "text", line + one.f[0].text_at, one.f[0].text_len);
            yyjson_mut_obj_add_int(d, x, "kind", one.f[0].kind);
        }
        yc_mem_facts_free(&one);
    }
    yc_botskill_waiting_json(d, yyjson_mut_obj_add_arr(d, o, "skills"), key.id);   /* BR2: its skills waiting (their record is a file) */
    const char *lists[2] = { p1, p2 }, *names[2] = { "waits", "doing" };
    for (int k = 0; k < 2; k++) {
        yyjson_mut_val *ids = yyjson_mut_obj_add_arr(d, o, names[k]);
        for (const char *p = lists[k] ? lists[k] + 1 : ""; *p >= '0' && *p <= '9';) {
            char *end;
            yyjson_mut_arr_add_sint(d, ids, strtoll(p, &end, 10));
            p = *end == ',' ? end + 1 : end;
        }
    }
    yyjson_mut_obj_add_bool(d, o, "looking", p3 && (p3[1] - '0') & 1);
    yyjson_mut_obj_add_bool(d, o, "looks", p3 && (p3[1] - '0') & 2);
    char *out = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return out;
}
