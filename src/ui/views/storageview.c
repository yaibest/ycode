/* The settings' Storage page (worktree step 6, docs/design/worktree/delete-restore.md): every worktree ycode made, by
 * project (removed projects' too), with its branch, its state, when it was last worked in and its size on disk (asked
 * for the rows built, RK_DIRSIZE on the BULK lane); keep it (the auto clean leaves it), show it, delete it (its snapshot
 * kept 30 days) or restore a deleted one; and the folders under the worktrees' root that are not registered, each with
 * its size, to move to the trash. The data is RK_STORAGE's, asked again each time the page is opened. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define STORAGE_ROWS 100

static void storage_cmd(int op, int64_t id, const char *path, int value) {
    yc_msg *m = yc_msg_new(CMD_STORAGE);
    m->i1 = op;
    m->ver = (uint64_t)id;
    m->s1 = yb_strdup(path);
    m->seq = value;
    yc_core_send(m);
}   /* worktrees shown: past it "N more" (the list is bounded at 500 by the core) */

void ui_home_short(const char *path, char *out, size_t cap) {   /* "~/..." for the home folder, the middle cut past 70 */
    const char *home = yb_home_dir();
    size_t hn = home ? strlen(home) : 0;
    char full[1200];
    if (hn && !strncmp(path, home, hn) && path[hn] == '/') yb_snprintf(full, sizeof full, "~%s", path + hn);
    else yb_snprintf(full, sizeof full, "%s", path);
    size_t n = strlen(full);
    if (n <= 70) { yb_snprintf(out, cap, "%s", full); return; }
    yb_snprintf(out, cap, "%.*s\xe2\x80\xa6%s", (int)yb_utf8_cut(full, n, 30), full, full + yb_utf8_ceil(full, n, n - 36));
}

static void size_text(const char *path, char *out, size_t cap) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_DIRSIZE, 0, 0, path }, YC_PRIO_BACKGROUND);
    if (!r->blob) { yb_snprintf(out, cap, "\xe2\x80\xa6"); return; }
    long long bytes = atoll(r->blob);
    const char *t = strchr(r->blob, '\t'), *t2 = t ? strchr(t + 1, '\t') : NULL;
    bool cut = t2 && t2[1] == '1';
    double mb = (double)bytes / (1024.0 * 1024.0);
    if (mb >= 1024) yb_snprintf(out, cap, "%s%.1f GB", cut ? "\xe2\x89\xa5" : "", mb / 1024.0);
    else if (mb >= 1) yb_snprintf(out, cap, "%s%.1f MB", cut ? "\xe2\x89\xa5" : "", mb);
    else yb_snprintf(out, cap, "%s%lld KB", cut ? "\xe2\x89\xa5" : "", (bytes + 1023) / 1024);
}

static int built_rows;   /* self test */
int ui_storage_test(int *loose) {
    *loose = -1;
    const ui_res *r = ui_res_use((yc_rkey){ RK_STORAGE, 0, 0, NULL }, YC_PRIO_VISIBLE);
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    if (d) *loose = (int)yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "loose"));
    yyjson_doc_free(d);
    return built_rows;
}

void ui_storage_page(cui_ctx *ui) {
    static uint64_t opened_frame;
    uint64_t f = cui_frame_count(ui);
    if (f - opened_frame > 2) ui_res_refresh((yc_rkey){ RK_STORAGE, 0, 0, NULL });   /* (shown again: asked again) */
    opened_frame = f;
    const ui_res *r = ui_res_use((yc_rkey){ RK_STORAGE, 0, 0, NULL }, YC_PRIO_VISIBLE);
    built_rows = 0;
    if (ui_res_wait(ui, r, "storage-wait", 5, 48, 0)) return;
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *root = yyjson_doc_get_root(d), *wts = yyjson_obj_get(root, "worktrees"), *loose = yyjson_obj_get(root, "loose");
    char where[1200], line[1600];
    const char *wt_root = yyjson_get_str(yyjson_obj_get(root, "root"));
    ui_home_short(wt_root ? wt_root : "", where, sizeof where);
    if (wt_root && *wt_root) kit_text(ui, TRS(storage_root, TS("path", where)), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    else kit_text(ui, TR(storage_root_projects), .small = true, .tone = KIT_TONE_MUTED, .fill = true);   /* (the default) */
    cui_gap(ui, 8);
    const char *section = NULL;
    bool open = false;
    size_t i, n;
    yyjson_val *w;
    int shown = 0, total = (int)yyjson_arr_size(wts);
    if (!total) kit_text(ui, TR(storage_none), .tone = KIT_TONE_MUTED, .fill = true);
    yyjson_arr_foreach(wts, i, n, w) {
        if (shown == STORAGE_ROWS) break;
        const char *proj = yyjson_get_str(yyjson_obj_get(w, "project"));
        bool gone = yyjson_get_bool(yyjson_obj_get(w, "project_gone"));
        char title[200];
        yb_snprintf(title, sizeof title, "%s", gone ? TR(storage_removed_projects) : proj && *proj ? proj : "?");
        if (!section || strcmp(section, title)) {
            if (open) kit_section_end(ui);
            kit_section_begin(ui, title);
            open = true;
            section = yyjson_get_str(yyjson_obj_get(w, "project"));
            if (gone) section = TR(storage_removed_projects);
        }
        int64_t id = yyjson_get_sint(yyjson_obj_get(w, "id"));
        int state = (int)yyjson_get_int(yyjson_obj_get(w, "state"));
        const char *path = yyjson_get_str(yyjson_obj_get(w, "path")), *branch = yyjson_get_str(yyjson_obj_get(w, "branch"));
        bool keep = yyjson_get_bool(yyjson_obj_get(w, "keep")), snapshot = yyjson_get_bool(yyjson_obj_get(w, "snapshot"));
        bool managed = yyjson_get_bool(yyjson_obj_get(w, "managed"));
        int64_t active = yyjson_get_sint(yyjson_obj_get(w, "active")), removed = yyjson_get_sint(yyjson_obj_get(w, "removed"));
        bool deleted = state == YC_WT_DELETED;
        if (deleted && (!snapshot || (int64_t)time(NULL) - removed > 30 * 86400)) continue;   /* past its 30 days: not restorable */
        cui_push_id_int(ui, (int)id);
        char when[40], size[40] = "";
        struct tm tm;
        yb_localtime(deleted ? removed : active, &tm);
        strftime(when, sizeof when, "%Y-%m-%d", &tm);
        ui_home_short(path ? path : "", where, sizeof where);
        if (!deleted && path) size_text(path, size, sizeof size);
        const char *st = deleted ? TR(storage_deleted) : state == YC_WT_MISSING ? TR(storage_missing) : state == YC_WT_READY ? TR(storage_ready) : TR(storage_other);
        ui_thread *by = model_thread(yyjson_get_sint(yyjson_obj_get(w, "attached")));   /* plan 25: a conversation's agent made it */
        char whose[260] = "";
        if (by) TRF(whose, sizeof whose, tree_by_thread, TS("title", by->title ? by->title : TR(common_thread)));
        const char *dot = " \xc2\xb7 ", *not_ours = managed ? "" : TR(tree_not_ours);
        yb_snprintf(line, sizeof line, "%s%s%s%s%s%s%s%s%s%s%s", where, dot, st, dot, when, size[0] ? dot : "", size, whose[0] ? dot : "", whose, *not_ours ? dot : "", not_ours);
        kit_setting_begin_ex(ui, "wt", branch && *branch ? branch : TR(storage_no_branch), &(kit_setting_opts){ .description = line });
        cui_row(ui, .gap = 4, .align = CUI_ALIGN_CENTER) {
            if (!deleted) {
                bool k = keep;
                if (managed && kit_checkbox(ui, "keep", TR(storage_keep), &k)) storage_cmd(YC_STORE_KEEP, id, NULL, k);
                if (!M.core.remote && path && kit_icon_button(ui, CUI_ICON_FOLDER_OPEN, TR(storage_show))) ui_cmd(CMD_REVEAL, 0, 0, path, NULL, 0, 0);
                if (managed && state == YC_WT_READY && kit_icon_button(ui, CUI_ICON_TRASH_2, TR(storage_delete))) storage_cmd(YC_STORE_DELETE, id, NULL, 0);
            } else if (kit_icon_button(ui, CUI_ICON_ROTATE_CCW, TR(storage_restore))) storage_cmd(YC_STORE_RESTORE, id, NULL, 0);
        }
        kit_setting_end(ui);
        cui_pop_id(ui);
        shown++;
        built_rows++;
    }
    if (open) kit_section_end(ui);
    if (total > STORAGE_ROWS) kit_text(ui, TRS(storage_more, TN("n", total - STORAGE_ROWS)), .small = true, .tone = KIT_TONE_MUTED);
    if (yyjson_arr_size(loose)) {
        cui_gap(ui, 16);
        kit_section_begin(ui, TR(storage_loose));
        yyjson_arr_foreach(loose, i, n, w) {
            const char *path = yyjson_get_str(w);
            if (!path) continue;
            cui_push_id_int(ui, 100000 + (int)i);
            char size[40];
            size_text(path, size, sizeof size);
            ui_home_short(path, where, sizeof where);
            kit_setting_begin_ex(ui, "loose", where, &(kit_setting_opts){ .description = size });
            cui_row(ui, .gap = 4, .align = CUI_ALIGN_CENTER) {
                if (!M.core.remote && kit_icon_button(ui, CUI_ICON_FOLDER_OPEN, TR(storage_show))) ui_cmd(CMD_REVEAL, 0, 0, path, NULL, 0, 0);
                if (kit_icon_button(ui, CUI_ICON_TRASH_2, TR(storage_trash))) storage_cmd(YC_STORE_TRASH, 0, path, 0);
            }
            kit_setting_end(ui);
            cui_pop_id(ui);
        }
        kit_section_end(ui);
    }
    yyjson_doc_free(d);
}

int64_t ui_storage_test_id_state(const char *path, int *state) {   /* self test: a worktree's row (and its state) by its path */
    const ui_res *r = ui_res_use((yc_rkey){ RK_STORAGE, 0, 0, NULL }, YC_PRIO_VISIBLE);
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    size_t i, n;
    yyjson_val *w;
    int64_t id = 0;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "worktrees"), i, n, w) {
        const char *p = yyjson_get_str(yyjson_obj_get(w, "path"));
        if (p && path && !strcmp(p, path)) { id = yyjson_get_sint(yyjson_obj_get(w, "id")); if (state) *state = (int)yyjson_get_int(yyjson_obj_get(w, "state")); }
    }
    yyjson_doc_free(d);
    return id;
}
int64_t ui_storage_test_id(const char *path) { return ui_storage_test_id_state(path, NULL); }
