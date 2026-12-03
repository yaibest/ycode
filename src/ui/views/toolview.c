/* A tool call's detail drawn (research/ycode-工具调用渲染调研.html 4.3): the shape core/agent/tooldetail.h
 * describes, whichever agent ran the tool. A command: the agent's words for it on its row, the command whole in a
 * block that wraps, its exit and time at the row's right. An edit: each file's diff, colored, folded at 12 lines.
 * The conversation's tool rows and the approval card draw with these; an item without a detail is drawn as
 * before (views/chat.c). A detail is parsed once per version of its item (a few kept, oldest out). */
#include "ui/ui_internal.h"
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YC_DETAIL_FILES_SHOWN 32   /* files drawn in a card: all a detail has (it keeps 32) */
#define PARSED 24   /* details kept parsed: more than a screen of tool rows; past it the oldest goes */

static struct { int64_t thread; int seq; uint64_t ver; yyjson_doc *doc; unsigned used; } parsed[PARSED];
static unsigned parse_clock;

static yyjson_val *detail_of(const ui_thread *t, const ui_item *it) {
    if (!it || !it->loaded || !it->detail) return NULL;
    int free_slot = 0;
    for (int i = 0; i < PARSED; i++) {
        if (parsed[i].doc && parsed[i].thread == t->id && parsed[i].seq == it->seq) {
            if (parsed[i].ver == it->ver) { parsed[i].used = ++parse_clock; return yyjson_doc_get_root(parsed[i].doc); }
            free_slot = i;   /* an older version: this slot */
            break;
        }
        if (parsed[i].used < parsed[free_slot].used) free_slot = i;
    }
    yyjson_doc_free(parsed[free_slot].doc);
    parsed[free_slot].doc = yyjson_read(it->detail, strlen(it->detail), 0);
    parsed[free_slot].thread = t->id;
    parsed[free_slot].seq = it->seq;
    parsed[free_slot].ver = it->ver;
    parsed[free_slot].used = ++parse_clock;
    yyjson_val *r = yyjson_doc_get_root(parsed[free_slot].doc);
    return yyjson_is_obj(r) ? r : NULL;
}

static const char *str(yyjson_val *o, const char *key) { return yyjson_get_str(yyjson_obj_get(o, key)); }

static int drew_cmds, drew_diffs, drew_asks;   /* self test */
static float cmd_width;                        /* self test: the widest command block last laid out */
float ui_tool_test_cmd_width(void) { return cmd_width; }
void ui_tool_test_counts(int *cmds, int *diffs, int *asks) { *cmds = drew_cmds; *diffs = drew_diffs; *asks = drew_asks; }

bool ui_tool_sum(const ui_thread *t, const ui_item *it, ui_tool_summary *s) {
    memset(s, 0, sizeof *s);
    s->exit_known = false;
    yyjson_val *d = detail_of(t, it);
    if (!d) return false;
    s->about = str(d, "about");
    yyjson_val *cmd = yyjson_obj_get(d, "cmd");
    s->line = str(cmd, "line");
    yyjson_val *ex = yyjson_obj_get(cmd, "exit"), *ms = yyjson_obj_get(cmd, "ms");
    if (yyjson_is_num(ex)) { s->exit_known = true; s->exit = (int)yyjson_get_num(ex); }
    s->ms = yyjson_is_num(ms) ? (long)yyjson_get_num(ms) : -1;
    s->interrupted = yyjson_get_bool(yyjson_obj_get(cmd, "interrupted"));
    size_t i, n;
    yyjson_val *f;
    yyjson_arr_foreach(yyjson_obj_get(d, "files"), i, n, f) {
        s->files++;
        s->added += (int)yyjson_get_num(yyjson_obj_get(f, "add"));
        s->removed += (int)yyjson_get_num(yyjson_obj_get(f, "del"));
        if (str(f, "diff")) s->diffs++;
    }
    return true;
}

/* the command, whole: "$ " and the line, wrapping, on the code blocks' background */
static void command_block(cui_ctx *ui, const char *line) {
    const yc_palette *p = ui_pal();
    char *shown = cui_frame_alloc(ui, strlen(line) + 3);
    snprintf(shown, strlen(line) + 3, "$ %s", line);
    cui_box(ui, .id = "cmd", .width = CUI_FILL, .pad_x = 12, .pad_y = 9, .radius = 8, .bg = ui_c(p->group_bg)) {
        kit_text(ui, shown, .small = true, .mono = true, .fill = true, .anywhere = true);
    }
    float w = cui_get_rect(ui, cui_make_id(ui, "cmd")).w;
    if (w > cmd_width) cmd_width = w;
}

/* a file's header over its diff when there are several, or it was added, removed or moved: its path, what was done */
static void file_head(cui_ctx *ui, yyjson_val *f) {
    const char *op = str(f, "op"), *path = str(f, "path"), *from = str(f, "from");
    char line[512], counts[48];
    if (from) snprintf(line, sizeof line, "%s \xe2\x86\x92 %s", from, path ? path : "");
    else snprintf(line, sizeof line, "%s", path ? path : "");
    snprintf(counts, sizeof counts, "+%d \xe2\x88\x92%d", (int)yyjson_get_num(yyjson_obj_get(f, "add")), (int)yyjson_get_num(yyjson_obj_get(f, "del")));
    const char *what = !op ? NULL : !strcmp(op, "add") ? TR(chat_file_added) : !strcmp(op, "delete") ? TR(chat_file_deleted)
                     : !strcmp(op, "move") ? TR(chat_file_moved) : NULL;
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, line, .small = true, .mono = true, .nowrap = true);
        if (what) kit_text(ui, what, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
        kit_text(ui, counts, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
    }
}

/* each file's diff (the first most of them), folded at fold lines; false when there is none to draw */
static bool file_diffs(cui_ctx *ui, yyjson_val *d, int fold, size_t most) {
    yyjson_val *files = yyjson_obj_get(d, "files");
    size_t i, n, shown = 0;
    yyjson_val *f;
    yyjson_arr_foreach(files, i, n, f) {
        const char *diff = str(f, "diff"), *op = str(f, "op");
        bool head = n > 1 || (op && strcmp(op, "update") && strcmp(op, "write"));
        if (!diff && !head) continue;
        if (shown == most) {   /* the rest only counted (the approval card stays short) */
            char rest[64];
            TRF(rest, sizeof rest, chat_files_more, TN("n", (int)(n - i)));
            kit_text(ui, rest, .small = true, .tone = KIT_TONE_DIM);
            break;
        }
        cui_push_id_int(ui, (int)i);
        if (head) file_head(ui, f);
        if (diff) ui_code_view(ui, "diff", "diff", diff, (int)strlen(diff), fold);
        yyjson_val *cut = yyjson_obj_get(f, "cut");
        if (yyjson_is_num(cut)) {
            char more[96];
            TRF(more, sizeof more, chat_diff_cut, TN("kb", (int)(yyjson_get_num(cut) / 1024)));
            kit_text(ui, more, .small = true, .tone = KIT_TONE_DIM);
        }
        cui_pop_id(ui);
        shown++;
    }
    return shown > 0;
}

bool ui_tool_body(cui_ctx *ui, const ui_thread *t, const ui_item *it, bool *output_too) {
    *output_too = true;
    yyjson_val *d = detail_of(t, it);
    if (!d) return false;
    bool drew = false;
    const char *line = str(yyjson_obj_get(d, "cmd"), "line");
    if (line && *line) { command_block(ui, line); drew = true; drew_cmds++; }
    if (file_diffs(ui, d, 12, YC_DETAIL_FILES_SHOWN)) {
        drew = true;
        drew_diffs++;
        *output_too = it->status == CUI_TASK_FAILED;   /* the diff says what was done; the tool's own words only when it failed */
    }
    return drew;
}

bool ui_tool_ask_body(cui_ctx *ui, const ui_thread *t, const ui_item *it) {
    yyjson_val *d = detail_of(t, it);
    if (!d) return false;
    const char *line = str(yyjson_obj_get(d, "cmd"), "line");
    if (line && *line) { command_block(ui, line); drew_asks++; return true; }
    bool drew = file_diffs(ui, d, 8, 2);
    drew_asks += drew;
    return drew;
}
