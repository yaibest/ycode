/* A tool call's detail drawn (research/ycode-工具调用渲染调研.html 4.3): the shape core/agent/tooldetail.h
 * describes, whichever agent ran the tool. A command: the agent's words for it on its row, the command whole in a
 * block that wraps, its exit and time at the row's right. An edit: each file's diff, colored, folded at 12 lines.
 * The conversation's tool rows and the approval card draw with these; an item without a detail is drawn as
 * before (views/chat.c). A detail is parsed once per version of its item (a few kept, oldest out). */
#include "ui/ui_internal.h"
#include <cui/cui_app.h>
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YC_DETAIL_FILES_SHOWN 32   /* files drawn in a card: all a detail has (it keeps 32) */
#define PARSED 24   /* details kept parsed: more than a screen of tool rows; past it the oldest goes */

typedef struct { int64_t thread; int seq; uint64_t ver; yyjson_doc *doc; unsigned used; } parse_slot;
static parse_slot details[PARSED], inputs[PARSED];   /* an item's detail; an opened one's input (its arguments as rows) */
static unsigned parse_clock;
static long parses;   /* the bench */
long ui_tool_test_parses(void) { return parses; }

/* text (an item's detail or input) parsed, kept for the item's version: its root object, NULL when it is not one */
static yyjson_val *parsed_of(parse_slot *slots, const ui_thread *t, const ui_item *it, const char *text) {
    if (!it || !it->loaded || !text || !*text) return NULL;
    int free_slot = 0;
    for (int i = 0; i < PARSED; i++) {
        if (slots[i].doc && slots[i].thread == t->id && slots[i].seq == it->seq) {
            if (slots[i].ver == it->ver) { slots[i].used = ++parse_clock; yyjson_val *r = yyjson_doc_get_root(slots[i].doc); return yyjson_is_obj(r) ? r : NULL; }
            free_slot = i;   /* an older version: this slot */
            break;
        }
        if (slots[i].used < slots[free_slot].used) free_slot = i;
    }
    parses++;
    yyjson_doc_free(slots[free_slot].doc);
    slots[free_slot].doc = yyjson_read(text, strlen(text), 0);
    slots[free_slot].thread = t->id;
    slots[free_slot].seq = it->seq;
    slots[free_slot].ver = it->ver;
    slots[free_slot].used = ++parse_clock;
    yyjson_val *r = yyjson_doc_get_root(slots[free_slot].doc);
    return yyjson_is_obj(r) ? r : NULL;
}

static yyjson_val *detail_of(const ui_thread *t, const ui_item *it) { return it ? parsed_of(details, t, it, it->detail) : NULL; }

static const char *str(yyjson_val *o, const char *key) { return yyjson_get_str(yyjson_obj_get(o, key)); }

static int drew_cmds, drew_diffs, drew_asks, drew_reads, drew_searches, drew_fetches, drew_inputs;   /* self test */
void ui_tool_test_more(int *reads, int *searches, int *fetches, int *ins) { *reads = drew_reads; *searches = drew_searches; *fetches = drew_fetches; *ins = drew_inputs; }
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
    yyjson_val *rd = yyjson_obj_get(d, "read"), *se = yyjson_obj_get(d, "search"), *fe = yyjson_obj_get(d, "fetch");
    s->read_path = str(rd, "path");
    s->read_from = (long)yyjson_get_num(yyjson_obj_get(rd, "from"));
    s->read_lines = (long)yyjson_get_num(yyjson_obj_get(rd, "lines"));
    s->read_total = (long)yyjson_get_num(yyjson_obj_get(rd, "total"));
    s->pattern = str(se, "pattern");
    s->search_in = str(se, "in");
    s->found = yyjson_is_num(yyjson_obj_get(se, "files")) ? (long)yyjson_get_num(yyjson_obj_get(se, "files")) : -1;
    s->url = str(fe, "url");
    s->query = str(fe, "query");
    s->code = (int)yyjson_get_num(yyjson_obj_get(fe, "code"));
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
    const kit_palette *p = kit_pal();
    char *shown = cui_frame_alloc(ui, strlen(line) + 3);
    yb_snprintf(shown, strlen(line) + 3, "$ %s", line);
    cui_box(ui, .id = "cmd", .width = CUI_FILL, .pad_x = 12, .pad_y = 9, .radius = 8, .bg = kit_c(p->group_bg)) {
        kit_text(ui, shown, .small = true, .mono = true, .fill = true, .anywhere = true);
    }
    float w = cui_get_rect(ui, cui_make_id(ui, "cmd")).w;
    if (w > cmd_width) cmd_width = w;
}

/* a file's header over its diff when there are several, or it was added, removed or moved: its path, what was done */
static void file_head(cui_ctx *ui, yyjson_val *f) {
    const char *op = str(f, "op"), *path = str(f, "path"), *from = str(f, "from");
    char line[512], counts[48];
    if (from) yb_snprintf(line, sizeof line, "%s \xe2\x86\x92 %s", from, path ? path : "");
    else yb_snprintf(line, sizeof line, "%s", path ? path : "");
    yb_snprintf(counts, sizeof counts, "+%d \xe2\x88\x92%d", (int)yyjson_get_num(yyjson_obj_get(f, "add")), (int)yyjson_get_num(yyjson_obj_get(f, "del")));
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

/* a path inside the thread's folder opened in a tab, at a line (1 based; 0 its top); one outside it is not a link */
static void open_at(const char *path, long line) {
    if (!path || yb_path_absolute(path) || path[0] == '~') return;   /* ("C:\\…" too) */
    ui_files *F = &M.files;
    free(F->reveal_path);
    F->reveal_path = yb_strdup(path);
    F->reveal_line = line > 0 ? (int)line : 1;
    F->reveal_at = F->reveal_len = 0;
    ui_tab_open_file(model_current_root(), path, true);
}

/* a path as a link when it opens (relative), else as text */
static void path_link(cui_ctx *ui, const char *id, const char *label, const char *path, long line) {
    if (path && !yb_path_absolute(path) && path[0] != '~') { if (kit_link(ui, id, label)) open_at(path, line); }
    else kit_text(ui, label, .small = true, .mono = true, .anywhere = true, .fill = true);
}

/* items whose read content was asked for (a read's content is not shown until then) */
#define REVEALED 32
static struct { int64_t thread; int seq; } revealed[REVEALED];
static int nrevealed;
static bool is_revealed(const ui_thread *t, const ui_item *it) {
    for (int i = 0; i < nrevealed; i++) if (revealed[i].thread == t->id && revealed[i].seq == it->seq) return true;
    return false;
}

/* a read: its file and lines, a link to them; its content only when asked for */
static bool read_body(cui_ctx *ui, const ui_thread *t, const ui_item *it, yyjson_val *rd, bool *output_too) {
    const char *path = str(rd, "path");
    if (!path) return false;
    long from = (long)yyjson_get_num(yyjson_obj_get(rd, "from")), lines = (long)yyjson_get_num(yyjson_obj_get(rd, "lines"));
    char label[1200];
    if (from > 0 && lines > 0) yb_snprintf(label, sizeof label, "%s:%ld\xe2\x80\x93%ld", path, from, from + lines - 1);
    else if (from > 0) yb_snprintf(label, sizeof label, "%s:%ld", path, from);
    else yb_snprintf(label, sizeof label, "%s", path);
    bool shown = is_revealed(t, it);
    cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_CENTER) {
        path_link(ui, "open", label, path, from);
        if (!shown && it->output && *it->output && kit_link(ui, "content", TR(chat_read_show))) {
            if (nrevealed == REVEALED) memmove(revealed, revealed + 1, sizeof revealed[0] * --nrevealed);
            revealed[nrevealed].thread = t->id;
            revealed[nrevealed++].seq = it->seq;
        }
    }
    *output_too = shown || it->status == CUI_TASK_FAILED;
    drew_reads++;
    return true;
}

/* a search: what for and where; the files found, each a link; the rest counted */
static bool search_body(cui_ctx *ui, yyjson_val *se, bool *output_too) {
    yyjson_val *hits = yyjson_obj_get(se, "hits");
    size_t n = yyjson_arr_size(hits);
    if (!n) return false;
    size_t i, m;
    yyjson_val *h;
    cui_column(ui, .width = CUI_FILL, .gap = 2) {
        yyjson_arr_foreach(hits, i, m, h) {
            const char *path = str(h, "path");
            long line = (long)yyjson_get_num(yyjson_obj_get(h, "line"));
            char label[1100], id[24];
            if (line > 0) yb_snprintf(label, sizeof label, "%s:%ld", path ? path : "", line);
            else yb_snprintf(label, sizeof label, "%s", path ? path : "");
            yb_snprintf(id, sizeof id, "hit-%d", (int)i);
            path_link(ui, id, label, path, line);
        }
        long found = (long)yyjson_get_num(yyjson_obj_get(se, "files"));
        if (found > (long)n) {
            char more[64];
            TRF(more, sizeof more, chat_files_more, TN("n", (int)(found - (long)n)));
            kit_text(ui, more, .small = true, .tone = KIT_TONE_DIM);
        }
    }
    *output_too = false;   /* its output is the same list */
    drew_searches++;
    return true;
}

/* a fetch: its url, a link out; a web search's results, each a link out */
static bool fetch_body(cui_ctx *ui, yyjson_val *fe) {
    const char *url = str(fe, "url");
    yyjson_val *rs = yyjson_obj_get(fe, "results");
    if (!url && !yyjson_arr_size(rs)) return false;
    cui_column(ui, .width = CUI_FILL, .gap = 2) {
        if (url && kit_link(ui, "url", url)) ui_open_url(url);
        size_t i, n;
        yyjson_val *r;
        yyjson_arr_foreach(rs, i, n, r) {
            char id[24];
            yb_snprintf(id, sizeof id, "result-%d", (int)i);
            const char *title = str(r, "title"), *u = str(r, "url");
            if (kit_link(ui, id, title ? title : u ? u : "") && u) ui_open_url(u);
        }
    }
    drew_fetches++;
    return true;
}

bool ui_tool_input(cui_ctx *ui, const ui_thread *t, const ui_item *it) {
    yyjson_val *in = parsed_of(inputs, t, it, it->input);
    if (!in || !yyjson_obj_size(in)) return false;
    const kit_palette *p = kit_pal();
    cui_column(ui, .width = CUI_FILL, .pad_x = 12, .pad_y = 9, .radius = 8, .gap = 4, .bg = kit_c(p->group_bg)) {
        size_t i, n;
        yyjson_val *k, *v;
        yyjson_obj_foreach(in, i, n, k, v) {
            if (i == 40) break;   /* an object of hundreds of keys: the first forty */
            char *val = yyjson_is_str(v) ? NULL : yyjson_val_write(v, 0, NULL);
            const char *shown = yyjson_is_str(v) ? yyjson_get_str(v) : val ? val : "";
            size_t len = strlen(shown);
            char *cut = NULL;
            if (len > 600) {   /* a long value: its start */
                size_t c = 600;
                while (c > 0 && ((unsigned char)shown[c] & 0xc0) == 0x80) c--;
                cut = yb_printf("%.*s\xe2\x80\xa6", (int)c, shown);
            }
            cui_push_id_int(ui, (int)i);
            cui_row(ui, .width = CUI_FILL, .gap = 10) {
                cui_box(ui, .width = CUI_PX(120)) { kit_text(ui, yyjson_get_str(k), .small = true, .mono = true, .tone = KIT_TONE_MUTED, .nowrap = true); }
                kit_text(ui, cut ? cut : shown, .small = true, .mono = true, .fill = true, .anywhere = true);
            }
            cui_pop_id(ui);
            free(cut);
            free(val);
        }
    }
    drew_inputs++;
    return true;
}

bool ui_tool_body(cui_ctx *ui, const ui_thread *t, const ui_item *it, bool *output_too) {
    *output_too = true;
    yyjson_val *d = detail_of(t, it);
    if (!d) return false;
    bool drew = false;
    yyjson_val *rd = yyjson_obj_get(d, "read"), *se = yyjson_obj_get(d, "search"), *fe = yyjson_obj_get(d, "fetch");
    const char *line = str(yyjson_obj_get(d, "cmd"), "line");
    if (line && *line) { command_block(ui, line); drew = true; drew_cmds++; }
    bool out = true;   /* each part may say the output is not wanted under it */
    if (rd && read_body(ui, t, it, rd, &out)) { drew = true; *output_too = out; }
    if (se && search_body(ui, se, &out)) { drew = true; *output_too = out; }
    if (fe && fetch_body(ui, fe)) drew = true;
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
