/* F7 in the window: a file's merge conflicts resolved one by one (ours, theirs, both: the core changes the file and,
 * none left, stages it), or handed to the agent on that folder; and the repository's recent commits, one's patch.
 * The data are resources (RK_CONFLICTS, RK_LOG, RK_COMMIT: core/git/history.c). Both are dialogs: their content in
 * their scroll area, their buttons below it. A patch's lines are built only in view (cui_virtual_list). */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define CONFLICT_ROWS 6        /* a side shown: its first lines, the rest "…" */
#define LOG_ROWS 50
#define LOG_HEIGHT 362.0f     /* the commits: twelve rows, more scroll */
#define LOG_REFS 2            /* branches and tags named on a row, the rest counted */
#define PATCH_LINES 40000      /* a patch's lines indexed (its 512 KB at most); past it not shown */
#define PATCH_ROW 18.0f

/* ---- conflicts ---- */
static struct { bool open; int64_t root; char path[1024]; int built; } C;

void ui_conflicts_open(int64_t root, const char *path) {   /* (0: closed) */
    C.open = root != 0;
    C.root = root;
    yb_snprintf(C.path, sizeof C.path, "%s", path ? path : "");
}

static void side(cui_ctx *ui, const char *title, const char *text) {
    char shown[1024];
    size_t at = 0;
    int lines = 0;
    const char *s = text ? text : "";
    while (*s && lines < CONFLICT_ROWS && at + 2 < sizeof shown) {
        if (*s == '\n') lines++;
        if (lines < CONFLICT_ROWS) shown[at++] = *s;
        s++;
    }
    shown[at] = 0;
    bool more = *s != 0;
    cui_column(ui, .width = CUI_FILL, .gap = 2) {
        kit_text(ui, title, .small = true, .tone = KIT_TONE_MUTED);
        kit_text(ui, at ? shown : TR(conflict_empty_side), .small = true, .mono = true, .fill = true, .tone = at ? KIT_TONE_TEXT : KIT_TONE_DIM);
        if (more) kit_text(ui, "\xe2\x80\xa6", .small = true, .tone = KIT_TONE_DIM);
    }
}

void ui_conflicts_dialog(cui_ctx *ui) {
    if (!C.open) return;
    const ui_res *r = ui_res_use((yc_rkey){ RK_CONFLICTS, C.root, 0, C.path }, YC_PRIO_VISIBLE);
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d);
    char title[1200];
    TRF(title, sizeof title, conflict_title, TS("file", C.path));
    C.built = 0;
    kit_dialog(ui, title, &C.open, .size = KIT_DIALOG_WIDE, .description = TR(conflict_desc)) {
        size_t i, n;
        yyjson_val *b;
        if (ui_res_wait(ui, r, "conflicts-wait", 2, 60, 0)) {}
        else if (!yyjson_arr_size(arr)) kit_text(ui, TR(conflict_none_left), .tone = KIT_TONE_ADDED, .fill = true);
        yyjson_arr_foreach(arr, i, n, b) {
            cui_push_id_int(ui, (int)i);
            int line = (int)yyjson_get_int(yyjson_obj_get(b, "line"));
            cui_column(ui, .width = CUI_FILL, .gap = 6, .pad_bottom = 10) {
                kit_text(ui, TRS(conflict_at_line, TN("line", line + 1)), .medium = true);
                cui_row(ui, .width = CUI_FILL, .gap = 12) {   /* (narrow: each side wraps in its half) */
                    side(ui, TR(conflict_ours), yyjson_get_str(yyjson_obj_get(b, "ours")));
                    side(ui, TR(conflict_theirs), yyjson_get_str(yyjson_obj_get(b, "theirs")));
                }
                cui_row(ui, .gap = 8) {
                    int how = -1;
                    if (kit_button(ui, "ours", TR(conflict_take_ours), KIT_BUTTON_NEUTRAL, true)) how = 0;
                    if (kit_button(ui, "theirs", TR(conflict_take_theirs), KIT_BUTTON_NEUTRAL, true)) how = 1;
                    if (kit_button(ui, "both", TR(conflict_take_both), KIT_BUTTON_NEUTRAL, true)) how = 2;
                    if (how >= 0) {
                        yc_msg *m = yc_msg_new(CMD_CONFLICT_TAKE);
                        m->ver = (uint64_t)C.root;
                        m->s1 = yb_strdup(C.path);
                        m->i1 = (int)i;   /* (the first one: after each, the list comes again) */
                        m->seq = how;
                        yc_core_send(m);
                    }
                }
            }
            kit_separator(ui);
            cui_pop_id(ui);
            C.built++;
        }
        kit_dialog_footer(ui) {
            ui_thread *t = ui_thread_on_root(C.root);
            if (t && yyjson_arr_size(arr) && kit_button(ui, "agent", TR(conflict_to_agent), KIT_BUTTON_NEUTRAL, !ui_thread_busy(t))) {
                char msg[1400];
                TRF(msg, sizeof msg, conflict_agent_message, TS("file", C.path));
                ui_cmd(CMD_PROMPT, 0, t->id, msg, NULL, 0, 0);
                ui_select_thread(t->id);
                C.open = false;
            }
            if (kit_button(ui, "close", TR(conflict_close), KIT_BUTTON_PRIMARY, true)) C.open = false;
        }
    }
    yyjson_doc_free(d);
}

int ui_conflicts_test_built(void) { return C.built; }

/* ---- the recent commits, one's patch ---- */
typedef struct { char oid[72], parent[2][72], author[64], subject[200], refs[256], when[24]; } commit_row;   /* (oids: 64 digits with SHA-256) */
static struct {
    bool open;
    int64_t root;
    uint64_t ver;
    commit_row rows[LOG_ROWS];
    kit_commit graph[LOG_ROWS]; /* the same, as shown: made with them, once a version */
    int n, picked;
    char shown[72];             /* the commit whose patch is shown, "" the list */
    uint64_t patch_ver, patch_epoch;
    char patch_of[72];          /* the commit the lines were indexed for (each commit's versions start at 1) */
    const char *patch;          /* the resource's text, set again each frame from the one used (a kept one may be freed) */
    int lines[PATCH_LINES + 1]; /* each line's start */
    int nlines;
    int stashes;                /* self test: the stashes listed last frame */
} H;

void ui_history_open(int64_t root) {   /* (0: closed) */
    memset(&H, 0, sizeof H);
    H.open = root != 0;
    H.root = root;
    H.picked = -1;
}

static void when_text(int64_t at, char *out, size_t cap) {   /* this year's without the year: the column is narrow */
    struct tm tm, now;
    yb_localtime(at, &tm);
    yb_localtime((int64_t)time(NULL), &now);
    strftime(out, cap, tm.tm_year == now.tm_year ? "%m-%d %H:%M" : "%Y-%m-%d", &tm);
}

static int row_of(const char *oid) {
    for (int i = 0; *oid && i < H.n; i++) if (!strcmp(H.rows[i].oid, oid)) return i;
    return -1;
}

static void decode_log(const ui_res *r) {
    if (!r->blob || r->ver == H.ver) return;
    H.ver = r->ver;
    char was[72];
    yb_snprintf(was, sizeof was, "%s", H.picked >= 0 && H.picked < H.n ? H.rows[H.picked].oid : "");
    H.n = 0;
    for (const char *line = r->blob; *line && H.n < LOG_ROWS;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        const char *f[7] = { line };
        int k = 1;
        for (const char *p = line; p < line + len && k < 7; p++) if (*p == '\t') f[k++] = p + 1;
        if (k == 7) {
            commit_row *c = &H.rows[H.n++];
            yb_snprintf(c->oid, sizeof c->oid, "%.*s", (int)(f[1] - f[0] - 1), f[0]);
            yb_snprintf(c->author, sizeof c->author, "%.*s", (int)(f[3] - f[2] - 1), f[2]);
            when_text((int64_t)atoll(f[3]), c->when, sizeof c->when);
            const char *p = f[4], *pe = f[5] - 1;   /* (a merge of more than two: its first two) */
            for (int j = 0; j < 2; j++) {
                const char *sp = p < pe ? memchr(p, ' ', (size_t)(pe - p)) : NULL, *e = sp ? sp : pe;
                yb_snprintf(c->parent[j], sizeof c->parent[j], "%.*s", (int)(e - p), p);
                p = sp ? sp + 1 : pe;
            }
            char refs[1024];
            yb_snprintf(refs, sizeof refs, "%.*s", (int)(f[6] - f[5] - 1), f[5]);
            kit_commit_refs(c->refs, sizeof c->refs, refs, LOG_REFS);
            yb_snprintf(c->subject, sizeof c->subject, "%.*s", (int)(line + len - f[6]), f[6]);
        }
        line = end ? end + 1 : line + len;
    }
    for (int i = 0; i < H.n; i++) {
        const commit_row *c = &H.rows[i];
        H.graph[i] = (kit_commit){ c->oid, c->subject, c->author, c->when, c->refs, { row_of(c->parent[0]), row_of(c->parent[1]) } };
    }
    H.picked = row_of(was);   /* (a commit made meanwhile moves the rows) */
}

static void index_patch(const ui_res *r) {
    if (!r->blob) return;
    H.patch = r->blob;   /* this frame's: the lines' offsets are into it */
    if (r->ver == H.patch_ver && ui_res_epoch() == H.patch_epoch && !strcmp(H.patch_of, H.shown)) return;
    H.patch_ver = r->ver;
    H.patch_epoch = ui_res_epoch();
    yb_snprintf(H.patch_of, sizeof H.patch_of, "%s", H.shown);
    H.nlines = 0;
    const char *s = r->blob;
    H.lines[H.nlines++] = 0;
    for (size_t i = 0; i < r->n && H.nlines < PATCH_LINES; i++) if (s[i] == '\n' && i + 1 < r->n) H.lines[H.nlines++] = (int)i + 1;
    H.lines[H.nlines] = (int)r->n;
}

static void patch_line(cui_ctx *ui, int k) {
    const char *s = H.patch + H.lines[k];
    int len = H.lines[k + 1] - H.lines[k];
    if (len > 0 && s[len - 1] == '\n') len--;
    char text[400];
    yb_snprintf(text, sizeof text, "%.*s", len < 399 ? len : 399, s);
    int tone = s[0] == '+' && strncmp(s, "+++", 3) ? KIT_TONE_ADDED : s[0] == '-' && strncmp(s, "---", 3) ? KIT_TONE_DELETED
             : !strncmp(s, "@@", 2) ? KIT_TONE_ACCENT : !strncmp(s, "diff ", 5) || !strncmp(s, "commit ", 7) ? KIT_TONE_TEXT : KIT_TONE_MUTED;
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(PATCH_ROW)) { kit_text(ui, text, .small = true, .mono = true, .nowrap = true, .tone = tone); }
}

static void stash_cmd(int op, const char *arg) {
    yc_msg *m = yc_msg_new(CMD_GIT_STASH);
    m->ver = (uint64_t)H.root;
    m->i1 = op;
    m->s1 = arg ? yb_strdup(arg) : NULL;
    yc_core_send(m);
}

/* F7's stash: "stash changes", then each stash (its message, ref and time): show its patch, apply, pop, drop (asked first) */
static void stash_section(cui_ctx *ui) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_STASHES, H.root, 0, NULL }, YC_PRIO_VISIBLE);
    H.stashes = 0;
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_top = 10) {
        kit_text(ui, TR(history_stashes), .medium = true, .fill = true);
        if (kit_button(ui, "stash-push", TR(history_stash_push), KIT_BUTTON_GHOST, true)) stash_cmd(YC_STASH_PUSH, NULL);
    }
    if (!r->blob || !r->n) { kit_text(ui, TR(history_stash_none), .small = true, .tone = KIT_TONE_DIM, .fill = true); return; }
    int k = 0;
    for (const char *p = r->blob, *end = r->blob + r->n; p < end && k < YC_STASH_MAX; k++) {
        const char *nl = memchr(p, '\n', (size_t)(end - p)), *le = nl ? nl : end;
        char line[400];
        yb_snprintf(line, sizeof line, "%.*s", (int)(le - p < 399 ? le - p : 399), p);
        p = nl ? nl + 1 : end;
        char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t1 || !t2) continue;
        *t1 = *t2 = 0;
        const char *ref = line, *msg = t2 + 1;
        char when[32], meta[96];
        struct tm tm;
        yb_localtime((int64_t)strtoll(t1 + 1, NULL, 10), &tm);
        strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm);
        yb_snprintf(meta, sizeof meta, "%s \xc2\xb7 %s", ref, when);
        cui_push_id_int(ui, 5000 + k);
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_y = 2) {
            cui_column(ui, .width = CUI_FILL, .gap = 1) {
                kit_text(ui, msg, .nowrap = true, .fill = true);
                kit_text(ui, meta, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true);
            }
            if (kit_icon_button(ui, CUI_ICON_EYE, TR(history_show))) yb_snprintf(H.shown, sizeof H.shown, "%s", ref);
            if (kit_icon_button(ui, CUI_ICON_DOWNLOAD, TR(history_stash_apply))) stash_cmd(YC_STASH_APPLY, ref);
            if (kit_icon_button(ui, CUI_ICON_UNDO_2, TR(history_stash_pop))) stash_cmd(YC_STASH_POP, ref);
            if (kit_icon_button(ui, CUI_ICON_TRASH_2, TR(history_stash_drop))) cui_popover_open(ui, "drop-ask");
            if (kit_confirm(ui, "drop-ask", .title = TRS(history_stash_drop_title, TS("name", msg)), .description = TR(history_stash_drop_desc), .action = TR(history_stash_drop))) stash_cmd(YC_STASH_DROP, ref);
        }
        cui_pop_id(ui);
        H.stashes++;
    }
}

#define STASHES_HIGH 200.0f   /* the stashes' part, at most: past it they scroll */

void ui_history_dialog(cui_ctx *ui) {
    if (!H.open) return;
    const ui_res *log = ui_res_use((yc_rkey){ RK_LOG, H.root, 0, NULL }, YC_PRIO_VISIBLE);
    decode_log(log);
    const char *title = TR(history_title);
    char ctitle[120];
    if (H.shown[0] && !strncmp(H.shown, "stash@", 6)) { TRF(ctitle, sizeof ctitle, history_stash_title, TS("id", H.shown)); title = ctitle; }
    else if (H.shown[0]) { char s10[11]; yb_snprintf(s10, sizeof s10, "%s", H.shown); TRF(ctitle, sizeof ctitle, history_commit_title, TS("id", s10)); title = ctitle; }
    kit_dialog(ui, title, &H.open, .size = KIT_DIALOG_WIDE, .fill = true) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_x = 14, .pad_y = 12) {
        if (H.shown[0]) {
            const ui_res *p = ui_res_use((yc_rkey){ RK_COMMIT, H.root, 0, H.shown }, YC_PRIO_VISIBLE);
            index_patch(p);
            ui_res_wait(ui, p, "patch-wait", 6, PATCH_ROW, 0);
            int first = 0, last = 0;
            if (!p->blob) H.nlines = 0;
            cui_virtual_list(ui, "patch", H.nlines, PATCH_ROW, CUI_FILL, &first, &last) {
                for (int k = first; k < last; k++) patch_line(ui, k);
            }
        } else {
            if (ui_res_wait(ui, log, "log-wait", 6, 34, 0)) {}
            else if (!H.n) kit_text(ui, TR(history_none), .tone = KIT_TONE_DIM, .fill = true);
            const float high = cui_get_rect(ui, cui_make_id(ui, "log-room")).h;   /* (what the stashes leave, as laid out last) */
            cui_box(ui, .id = "log-room", .width = CUI_FILL, .height = CUI_FILL, .clip = true) {
                const int open = kit_commit_graph(ui, "log", H.graph, H.n, &H.picked, high > 0 ? high : LOG_HEIGHT);
                if (open >= 0) yb_snprintf(H.shown, sizeof H.shown, "%s", H.rows[open].oid);
            }
            const float stash = cui_scroll_get(ui, "stashes").content_h;
            cui_scroll(ui, .id = "stashes", .width = CUI_FILL, .height = CUI_PX(stash > 0 && stash < STASHES_HIGH ? stash : STASHES_HIGH)) stash_section(ui);
        }
        }
        kit_dialog_footer(ui) {
            if (H.shown[0] && kit_button(ui, "back", TR(history_back), KIT_BUTTON_GHOST, true)) H.shown[0] = 0;
            if (kit_button(ui, "close", TR(conflict_close), KIT_BUTTON_PRIMARY, true)) H.open = false;
        }
    }
}

/* self test */
int ui_history_test_merges(void) {   /* commits with both their parents in the list */
    int k = 0;
    for (int i = 0; i < H.n; i++) k += H.graph[i].parent[0] > i && H.graph[i].parent[1] > i;
    return k;
}
int ui_history_test(int *patch_lines) { *patch_lines = H.shown[0] ? H.nlines : 0; return H.n; }
void ui_history_test_show(int i) { if (i >= 0 && i < H.n) yb_snprintf(H.shown, sizeof H.shown, "%s", H.rows[i].oid); }
int ui_history_test_stashes(void) { return H.stashes; }
void ui_history_test_stash(int op, const char *ref) { stash_cmd(op, ref); }
void ui_history_test_show_ref(const char *ref) { yb_snprintf(H.shown, sizeof H.shown, "%s", ref); }
