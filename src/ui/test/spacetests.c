/* The self tests of batch 23, spaces (docs/design/product/spaces.md; tests/run.sh runs each): one a variable
 * YCODE_SELFTEST_<NAME>, its value a folder the projects are made in. selftest.c calls selftest_spaces each frame. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include "ui/views/dockdrop.h"
#include "ui/views/projpick.h"
#include "ui/views/threadlist_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ykit/tilefx.h>

static const ui_project *project_at(const char *end) {   /* the one whose folder ends so */
    size_t n = strlen(end);
    for (int i = 0; i < M.nprojects; i++) {
        const char *p = M.projects[i].path;
        if (p && strlen(p) >= n && !strcmp(p + strlen(p) - n, end)) return &M.projects[i];
    }
    return NULL;
}

static void add_projects(const char *dir, const char *format, int n) {   /* format: "group/p-%02d" */
    for (int i = 0; i < n; i++) {
        char name[200], p[1100];
        yb_snprintf(name, sizeof name, format, i);
        yb_snprintf(p, sizeof p, "%s/%s", dir, name);
        yb_fs_mkdirs(p, YB_FS_SHARED, NULL);
        ui_cmd(CMD_ADD_PROJECT, 0, 0, p, NULL, 0, 0);   /* trusted by the test: no dialog */
    }
}

static bool shown_is(const ui_project *p) { const ui_project *cur = model_current_project(); return p && cur && cur->id == p->id; }

/* PROJJUMP (SP8): 40 projects; "#" finds one, Enter goes to it; a plain query lists it after the files, Enter's first row
 * still the file; back to the last project, twice; the last used first with no name */
static bool jump_test(cui_ctx *ui) {
    static int phase, found, went, after, back, again, order, ms_ok;
    static int64_t first;
    static double at;
    const char *dir = getenv("YCODE_SELFTEST_PROJJUMP");
    const ui_project *p = project_at("/jump-17");
    int64_t top = 0;
    switch (phase) {
    case 0:
        first = M.selected;
        add_projects(dir, "jump-%02d", 40);
        at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(M.nprojects < 41, at, 30)) return true;
        ui_picker_open_query(ui, "#jump17");
        phase = 2; at = yb_now(); break;
    case 2:
        if (STILL_WAITING(ui_picker_test_projects(&top) < 1, at, 5)) return true;
        ui_picker_test_projects(&top);
        found = p && top == p->id;
        selftest_shot("projjump-name");
        phase = 3; break;
    case 3: ui_picker_test_enter(); phase = 4; at = yb_now(); break;
    case 4:
        if (STILL_WAITING(!shown_is(p), at, 10)) return true;
        went = 1;
        ui_project_go_back();
        phase = 5; at = yb_now(); break;
    case 5:
        if (STILL_WAITING(M.selected != first, at, 10)) return true;
        back = 1;
        ui_project_go_back();
        phase = 6; at = yb_now(); break;
    case 6:
        if (STILL_WAITING(!shown_is(p), at, 10)) return true;
        again = 1;
        ui_project_go_back();
        phase = 7; at = yb_now(); break;
    case 7:   /* on the first again: a plain query has the file, then a project */
        if (STILL_WAITING(M.selected != first, at, 10)) return true;
        ui_picker_open_query(ui, "m");   /* main.c, README.md; "jump-.." */
        phase = 8; at = yb_now(); break;
    case 8:
        if (STILL_WAITING(ui_picker_test_hits() < 1 || ui_picker_test_projects(NULL) < 1, at, 10)) return true;
        after = ui_picker_test_projects(NULL) == 3;
        selftest_shot("projjump-files");
        phase = 9; break;
    case 9: {
        int tabs = M.ntabs;
        ui_picker_test_enter();   /* the first row: the file */
        after = after && M.ntabs >= tabs && M.selected == first;
        ui_picker_open_query(ui, "#");
        phase = 10; at = yb_now(); break;
    }
    case 10: {
        if (STILL_WAITING(ui_picker_test_projects(&top) < 10, at, 5)) return true;
        ui_picker_test_projects(&top);
        order = p && top == p->id;   /* the last used but the one shown */
        selftest_shot("projjump-recent");
        double t0 = yb_now();
        for (int i = 0; i < 20; i++) { ui_picker_test_query(i % 2 ? "#jump" : "#j"); ui_picker_test_sel(-1); ui_picker_test_enter(); ui_picker_open(ui); }
        double ms = (yb_now() - t0) * 1000 / 20;
        fprintf(stderr, "selftest: projjump rank %.3f ms\n", ms);
        ms_ok = ms < 4;
        ui_picker_test_close(ui);
        phase = 11; break;
    }
    default:
        fprintf(stderr, "selftest: projjump found=%d went=%d back=%d again=%d after=%d order=%d ms=%d\n", found, went, back, again, after, order, ms_ok);
        selftest_done("YCODE_SELFTEST_PROJJUMP");
    }
    return true;
}

/* ---- the Dock with spaces ---- */

static int64_t space_named(const char *name) { for (int i = 0; i < M.nspaces; i++) if (!strcmp(M.spaces[i].name, name)) return M.spaces[i].id; return 0; }
static int64_t id_at(const char *end) { const ui_project *p = project_at(end); return p ? p->id : 0; }
static int64_t space_at(const char *end) { return ui_space_of(project_at(end)); }
static void point(cui_ctx *ui, cui_rect r) { if (r.w > 0) cui_input_mouse_move(ui, r.x + r.w / 2, r.y + r.h / 2); }
static bool in_window(cui_ctx *ui, cui_rect r) { cui_vec2 v = cui_viewport_size(ui); return r.w > 0 && r.x >= 0 && r.y >= 0 && r.x + r.w <= v.x && r.y + r.h <= v.y; }
/* Esc until no dialog is open: the first leaves the field being typed in, the next shuts it. True while at it */
static bool dialogs_shut(cui_ctx *ui) {
    static double pressed;
    if (!ui_space_test_dialog(NULL)) return false;
    cui_request_wakeup(ui, 0.1f);
    if (yb_now() - pressed > 0.25) { pressed = yb_now(); cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); cui_input_key(ui, CUI_KEY_ESCAPE, false, 0); }
    return true;
}
static int in_space(int64_t s) { int n = 0; for (int i = 0; i < M.nprojects; i++) n += !M.projects[i].bot && ui_space_of(&M.projects[i]) == s; return n; }

static int64_t nth_in(int64_t space, int k) { for (int i = 0; i < M.nprojects; i++) if (!M.projects[i].bot && ui_space_of(&M.projects[i]) == space && !k--) return M.projects[i].id; return 0; }

/* projects added: `big` in "big", 6 in "small", 4 apart; made two spaces of the first two folders. True while at it */
static bool two_spaces(const char *dir, int big, int64_t *b, int64_t *s) {
    static int step;
    static double at;
    int64_t ids[64];
    int n = 0;
    switch (step) {
    case 0:
        add_projects(dir, "big/ycode-part-%02d", big);
        add_projects(dir, "small/s-%02d", 6);
        add_projects(dir, "loose-%d/lone", 4);
        at = yb_now(); step = 1; return true;
    case 1:
        if (STILL_WAITING(M.nprojects < big + 11, at, 30)) return true;
        for (int i = 0; i < M.nprojects; i++) if (strstr(M.projects[i].path, "/big/")) ids[n++] = M.projects[i].id;
        ui_space_new("Big", ids, n, 0, UI_SPACE_SAY);
        n = 0;
        for (int i = 0; i < M.nprojects; i++) if (strstr(M.projects[i].path, "/small/")) ids[n++] = M.projects[i].id;
        ui_space_new("小教", ids, n, 0, UI_SPACE_SAY);
        at = yb_now(); step = 2; return true;
    case 2:
        if (STILL_WAITING(M.nspaces < 2 || in_space(space_named("小教")) != 6, at, 10)) return true;
        *b = space_named("Big"); *s = space_named("小教");
        step = 3; return true;
    default: return false;
    }
}

/* a press at that place, the pointer resting on it first; true while at it */
static bool press_at(cui_ctx *ui, cui_rect r, float fx);
static void esc_key(cui_ctx *ui) { cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); cui_input_key(ui, CUI_KEY_ESCAPE, false, 0); }

#define BIG 56   /* more than the panel has room for, at either size */
/* SPACEDOCK (SP3, SP4): 67 projects, a space of 56, one of 6, five in none. The bottom Dock is the panel: a row each, in
 * the window, no more cells built than in view; "N more" shows the rest of its row; a row folds and unfolds by its name;
 * a cell goes there and the Dock goes; the first place's key; the filter: a match chosen, Enter goes to it; Esc empties
 * the filter, then shuts it. Off: one strip of them all. The rail: icons at rest, the pointer widens it, a cell goes
 * there and it is narrow again. The dialogs; disbanded and undone */
static bool dock_test(cui_ctx *ui) {
    static int phase, bottom, more, fold, cell, key, found, esc, off, rail, wide, narrow, dialogs, undone, tiles;
    static int64_t big, few;
    static double at;
    static int few_cells;
    float w, k;
    bool handle;
    cui_rect r;
    bool up = ui_dock_test_bottom(&tiles, &w, &handle);
    int cells = ui_dock_test_panel(ui, &r, &k);
    #define TILE(kind, id) ui_dock_test_tile(kind, id)
    switch (phase) {
    case 0:
        if (two_spaces(getenv("YCODE_SELFTEST_SPACEDOCK"), BIG, &big, &few)) return true;
        ui_pref_set(PREF_DOCK_IDE, 2);
        ui_pref_set(PREF_DOCK_SPACES, 1);
        ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
        at = yb_now(); phase = 1; break;
    case 1:
        if (yb_now() - at < 0.4) break;
        ui_dock_key_open(ui); at = yb_now(); phase = 2; break;
    case 2:
        if (STILL_WAITING(!up || cells < 12 || TILE(DT_ROW, 0).w <= 0, at, 10)) return true;
        if (yb_now() - at < 0.5) break;
        bottom = in_window(ui, r) && TILE(DT_ROW, big).w > 0 && TILE(DT_ROW, few).w > 0 && TILE(DT_CELL, id_at("/loose-3/lone")).w > 0;
        few_cells = cells;
        selftest_shot("spacedock-panel");
        phase = 3; break;
    case 3:   /* the big one's rest, by "N more": beside the last cell shown */
        {
            cui_rect v = { 0 };
            for (int i = 0; i < BIG; i++) { cui_rect c = TILE(DT_CELL, nth_in(big, i)); if (c.w > 0) v = c; }
            v.x += v.w + 2;
            if (press_at(ui, v, 0.5f)) return true;
        }
        at = yb_now(); phase = 4; break;
    case 4:
        if (STILL_WAITING(cells <= few_cells, at, 5)) return true;
        if (yb_now() - at < 0.4) break;
        more = in_window(ui, r);
        selftest_shot("spacedock-more");
        phase = 5; break;
    case 5: ui_dock_fold(big, false); at = yb_now(); phase = 6; break;
    case 6:   /* folded by its name: its icons side by side, the names gone; the one after it moves up, the panel as high as it was */
        if (press_at(ui, TILE(DT_HEAD, big), 0.5f)) return true;
        at = yb_now(); phase = 7; break;
    case 7:
        if (STILL_WAITING(!ui_dock_folded(big) || TILE(DT_CELL, nth_in(big, BIG - 1)).w <= 0, at, 3)) return true;
        if (yb_now() - at < 0.4) break;
        fold = up && TILE(DT_CELL, nth_in(few, 0)).w > 100 && TILE(DT_CELL, nth_in(big, 0)).w == 36 && TILE(DT_CELL, nth_in(big, 0)).h == TILE(DT_CELL, nth_in(few, 0)).h;
        selftest_shot("spacedock-folded");
        phase = 8; break;
    case 8:
        if (press_at(ui, TILE(DT_HEAD, big), 0.5f)) return true;
        at = yb_now(); phase = 9; break;
    case 9:
        if (STILL_WAITING(ui_dock_folded(big) || TILE(DT_CELL, nth_in(big, 1)).w < 100, at, 3)) return true;
        if (yb_now() - at < 0.4) break;
        phase = 10; break;
    case 10:   /* a cell: there, the Dock gone */
        if (press_at(ui, TILE(DT_CELL, nth_in(big, 1)), 0.5f)) return true;
        at = yb_now(); phase = 11; break;
    case 11:
        if (STILL_WAITING(!shown_is(model_project(nth_in(big, 1))) || up, at, 5)) return true;
        cell = 1;
        ui_dock_fold(big, true);
        ui_dock_project(1);   /* (the folded one left out: the first of the next) */
        at = yb_now(); phase = 12; break;
    case 12:
        if (STILL_WAITING(!shown_is(model_project(nth_in(few, 0))), at, 5)) return true;
        key = 1;
        cui_input_mouse_move(ui, 5, 300);
        ui_dock_key_open(ui); at = yb_now(); phase = 13; break;
    case 13:
        if (STILL_WAITING(!up, at, 5)) return true;
        if (yb_now() - at < 0.5) break;
        cui_input_text(ui, "part-17"); at = yb_now(); phase = 14; break;   /* (the keyboard is the field's; the folded row opens for it) */
    case 14:
        if (STILL_WAITING(TILE(DT_CELL, id_at("/ycode-part-17")).w <= 0, at, 5)) return true;
        if (yb_now() - at < 0.4) break;
        selftest_shot("spacedock-filter");
        cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0);
        at = yb_now(); phase = 15; break;
    case 15:
        if (STILL_WAITING(!shown_is(project_at("/ycode-part-17")) || up, at, 5)) return true;
        found = ui_dock_folded(big);   /* (it opened for the filter alone) */
        ui_dock_fold(big, false);
        ui_dock_key_open(ui); at = yb_now(); phase = 16; break;
    case 16:
        if (yb_now() - at < 0.4) break;
        cui_input_text(ui, "zz"); at = yb_now(); phase = 17; break;
    case 17:
        if (yb_now() - at < 0.2) break;
        esc_key(ui); at = yb_now(); phase = 18; break;
    case 18:
        if (yb_now() - at < 0.3) break;
        esc = up;
        esc_key(ui); at = yb_now(); phase = 19; break;
    case 19:
        if (STILL_WAITING(up, at, 3)) return true;
        ui_pref_set(PREF_DOCK_SPACES, 0);
        ui_dock_key_open(ui); at = yb_now(); phase = 20; break;
    case 20:   /* off: one strip */
        if (STILL_WAITING(!up || tiles != BIG + 11 || TILE(DT_PROJECT, nth_in(few, 2)).w <= 0, at, 5)) return true;
        if (yb_now() - at < 0.6) break;
        off = 1;
        selftest_shot("spacedock-strip");
        phase = 21; break;
    case 21:
        ui_pref_set(PREF_DOCK_SPACES, 1);
        cui_input_mouse_move(ui, 500, 200);
        ui_pref_set(PREF_DOCK_IDE, 1);
        at = yb_now(); phase = 22; break;
    case 22:
        if (STILL_WAITING(cells < 8 || TILE(DT_CELL, nth_in(big, 2)).w <= 0, at, 5)) return true;
        if (yb_now() - at < 0.8) break;
        rail = k <= 0 && r.w <= 53;
        selftest_shot("spacedock-rail");
        phase = 23; break;
    case 23:
        cui_input_mouse_move(ui, 26, 200);
        if (STILL_WAITING(k < 1, at, 5)) return true;
        if (yb_now() - at < 1.2) break;
        wide = in_window(ui, r) && r.w > 200;
        selftest_shot("spacedock-rail-wide");
        phase = 24; break;
    case 24:
        if (press_at(ui, TILE(DT_CELL, nth_in(big, 2)), 0.6f)) return true;
        at = yb_now(); phase = 25; break;
    case 25:
        if (STILL_WAITING(!shown_is(model_project(nth_in(big, 2))) || k > 0, at, 3)) return true;
        if (yb_now() - at < 0.6) break;
        narrow = k <= 0;   /* (the pointer still over it: it has to leave first) */
        phase = 26; break;
    case 26:
        cui_input_mouse_move(ui, 500, 200);
        ui_dock_fold(big, true);
        ui_dock_key_open(ui); at = yb_now(); phase = 27; break;
    case 27:
        if (STILL_WAITING(k < 1, at, 3)) return true;
        if (yb_now() - at < 0.5) break;
        selftest_shot("spacedock-rail-folded");
        esc_key(ui); at = yb_now(); phase = 28; break;
    case 28:
        if (STILL_WAITING(k > 0, at, 3)) return true;
        ui_dock_fold(big, false);
        ui_space_new_open(id_at("/loose-1/lone"));
        at = yb_now(); phase = 29; break;
    case 29: {
        int n = 0;
        if (yb_now() - at < 0.5) break;
        dialogs = ui_space_test_dialog(&n) == 1 && n == 1;
        selftest_shot("spacedock-new");
        phase = 30; break;
    }
    case 30: at = yb_now(); phase = 31; break;
    case 31:
        if (STILL_WAITING(dialogs_shut(ui), at, 3)) return true;
        if (yb_now() - at < 0.5) break;
        ui_space_choose_open(big); at = yb_now(); phase = 32; break;
    case 32: {
        int n = 0;
        if (yb_now() - at < 0.4) break;
        dialogs = dialogs && ui_space_test_dialog(&n) == 1 && n == BIG;
        selftest_shot("spacedock-choose");
        phase = 33; break;
    }
    case 33: at = yb_now(); phase = 34; break;
    case 34:
        if (STILL_WAITING(dialogs_shut(ui), at, 3)) return true;
        ui_space_disband(few);
        at = yb_now(); phase = 35; break;
    case 35:
        if (STILL_WAITING(M.nspaces != 1 || in_space(0) != 11, at, 5)) return true;
        if (yb_now() - at < 0.4) break;
        selftest_shot("spacedock-disbanded");
        phase = 36; break;
    case 36: ui_spaces_test_undo(); at = yb_now(); phase = 37; break;
    case 37:
        few = space_named("小教");
        if (STILL_WAITING(!few || in_space(few) != 6 || M.spaces[1].id != few, at, 5)) return true;
        undone = 1; phase = 100; break;
    default:
        fprintf(stderr, "selftest: spacedock bottom=%d more=%d fold=%d cell=%d key=%d found=%d esc=%d off=%d rail=%d wide=%d narrow=%d dialogs=%d undone=%d\n",
                bottom, more, fold, cell, key, found, esc, off, rail, wide, narrow, dialogs, undone);
        fprintf(stderr, "selftest: spacedock build_ms=%.3f\n", ui_dock_test_build_ms());
        selftest_done("YCODE_SELFTEST_SPACEDOCK");
    }
    #undef TILE
    return true;
}

/* one drag with the pointer: pressed on `from`, to `to` (looked up each frame: tiles move), let go after `rest` seconds
 * there. True while at it. fx: across the target, 0.5 its middle */
static int drag_step;
static bool drag_still;   /* the target settled on half way: what is aimed at moves aside */
static bool drag(cui_ctx *ui, cui_rect from, cui_rect to, float fx, double rest, const char *shot_name) {
    static double at;
    static float x, y;
    static cui_rect goal;
    double now = yb_now();
    switch (drag_step) {
    case 0:
        if (from.w <= 0) return true;
        x = from.x + from.w / 2; y = from.y + from.h / 2;
        cui_input_mouse_move(ui, x, y); at = now; drag_step = 1; return true;
    case 1:
        if (from.w > 0) { x = from.x + from.w / 2; y = from.y + from.h / 2; cui_input_mouse_move(ui, x, y); }
        if (now - at < 0.12) return true;
        cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); drag_step = 2; goal.w = 0; return true;
    case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9:
        if (!drag_still || drag_step < 6 || goal.w <= 0) goal = to;
        to = goal;
        if (to.w <= 0) return true;
        x += (to.x + to.w * fx - x) / (float)(10 - drag_step); y += (to.y + to.h / 2 - y) / (float)(10 - drag_step);
        cui_input_mouse_move(ui, x, y); at = now; drag_step++; return true;
    case 10:
        if (now - at < rest) { cui_request_wakeup(ui, 0.02f); return true; }
        if (shot_name) selftest_shot(shot_name);
        drag_step = 11; return true;
    case 11: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = now; drag_step = 12; return true;
    default:
        if (now - at < 0.35) { cui_request_wakeup(ui, 0.02f); return true; }
        drag_step = 0;
        drag_still = false;
        return false;
    }
}


/* SPACEDRAG (SP5), each row of the design's table, by the pointer: into another space, last (its empty part) and at a
 * place; out to the ones in none; an empty space; the box for a new one: its name to be typed, undone; a space by its
 * name before another; Esc; the last one in none taken out and put back by the foot; the rail: widened by the drag; the
 * strip, with the panel off: the order, its space kept */
static bool drag_test(cui_ctx *ui) {
    static int phase, into, placed, out, made, named, unmade, spaces, esc, box, rail, stripped;
    static int64_t big, few, a, b, c, d, moved;
    static double at;
    static int before;
    int tiles;
    float w, k;
    bool handle, up = ui_dock_test_bottom(&tiles, &w, &handle);
    ui_dock_test_panel(ui, NULL, &k);
    #define TILE(k, id) ui_dock_test_tile(k, id)
    switch (phase) {
    case 0:
        if (two_spaces(getenv("YCODE_SELFTEST_SPACEDRAG"), 8, &big, &few)) return true;
        a = id_at("/loose-0/lone"); b = id_at("/loose-1/lone"); c = id_at("/loose-2/lone"); d = id_at("/loose-3/lone");
        ui_pref_set(PREF_DOCK_IDE, 2);
        ui_pref_set(PREF_DOCK_SPACES, 1);
        ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
        at = yb_now(); phase = 1; break;
    case 1:
        if (yb_now() - at < 0.4) break;
        ui_dock_key_open(ui); at = yb_now(); phase = 2; break;
    case 2:
        if (STILL_WAITING(!up || TILE(DT_CELL, d).w <= 0, at, 10)) return true;
        if (yb_now() - at < 0.4) break;
        phase = 3; break;
    case 3:   /* on its name: in it (at the place it was led over on the way) */
        if (drag(ui, TILE(DT_CELL, a), TILE(DT_HEAD, few), 0.5f, 0.3, "spacedrag-into")) return true;
        into = space_at("/loose-0/lone") == few && up;
        phase = 4; break;
    case 4:   /* on a cell: its place */
        drag_still = true;
        if (drag(ui, TILE(DT_CELL, b), TILE(DT_CELL, nth_in(few, 1)), 0.4f, 0.4, "spacedrag-place")) return true;
        placed = space_at("/loose-1/lone") == few && nth_in(few, 1) == b;
        phase = 5; break;
    case 5:   /* out again, to the first in none */
        drag_still = true;
        if (drag(ui, TILE(DT_CELL, b), TILE(DT_CELL, nth_in(0, 0)), 0.4f, 0.3, "spacedrag-out")) return true;
        out = !space_at("/loose-1/lone") && nth_in(0, 0) == b;
        phase = 6; break;
    case 6: {   /* the foot's box: a space of it, its name to be typed. (Dragged up a little first: the box comes with the drag) */
        cui_rect to = TILE(DT_NEW, 0);
        if (to.w <= 0) to = (cui_rect){ TILE(DT_CELL, c).x, TILE(DT_CELL, c).y - 20, 100, 20 };
        if (drag(ui, TILE(DT_CELL, c), to, 0.5f, 0.3, "spacedrag-new")) return true;
        at = yb_now(); phase = 7; break;
    }
    case 7:
        if (STILL_WAITING(M.nspaces != 3 || !ui_dock_test_naming(), at, 3)) return true;
        if (yb_now() - at < 0.5) break;
        made = space_at("/loose-2/lone") && in_space(space_at("/loose-2/lone")) == 1 && up;
        selftest_shot("spacedrag-named");
        phase = 8; break;
    case 8: cui_input_text(ui, "Mine"); phase = 9; break;
    case 9: cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0); at = yb_now(); phase = 10; break;
    case 10: {
        const ui_space *s = ui_space_get(space_at("/loose-2/lone"));
        if (STILL_WAITING(!s || !strstr(s->name, "Mine"), at, 3)) return true;
        named = !ui_dock_test_naming();
        ui_spaces_test_undo(); at = yb_now(); phase = 11; break;
    }
    case 11:
        if (STILL_WAITING(M.nspaces != 2, at, 3)) return true;
        if (yb_now() - at < 0.5) break;
        unmade = !space_at("/loose-2/lone") && up;
        phase = 12; break;
    case 12:   /* the second space before the first, by its name */
        drag_still = true;
        if (drag(ui, TILE(DT_HEAD, few), (cui_rect){ TILE(DT_ROW, big).x, TILE(DT_ROW, big).y, 200, 20 }, 0.4f, 0.4, "spacedrag-spaces")) return true;
        spaces = M.spaces[0].id == few && M.spaces[1].id == big;
        before = in_space(0);
        phase = 13; break;
    case 13:   /* Esc while over another space: nothing */
        if (drag_step < 10) { drag(ui, TILE(DT_CELL, c), TILE(DT_HEAD, big), 0.5f, 5, NULL); return true; }
        esc_key(ui);
        drag_step = 0; at = yb_now(); phase = 14; break;
    case 14:
        if (yb_now() - at < 0.3) break;
        cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
        at = yb_now(); phase = 15; break;
    case 15: {
        if (yb_now() - at < 0.4) break;
        esc = in_space(0) == before && !space_at("/loose-2/lone") && up && !ui_dock_test_dragging() && !ui_dock_folded(big);   /* (letting go was no click on the name under it) */
        int64_t ids[YC_SPACE_IDS];   /* every one in a space: no row for those in none, the foot takes one out */
        int n = 0;
        for (int i = 0; i < M.nprojects; i++) if (!M.projects[i].bot && ui_space_of(&M.projects[i]) != few) ids[n++] = M.projects[i].id;
        ui_space_set(big, ids, n);
        at = yb_now(); phase = 16; break;
    }
    case 16:
        if (STILL_WAITING(in_space(0) || TILE(DT_ROW, 0).w > 0, at, 3)) return true;
        if (yb_now() - at < 0.4) break;
        moved = nth_in(few, 0);
        phase = 17; break;
    case 17: {
        cui_rect to = TILE(DT_ROW, 0);
        if (to.w <= 0) to = (cui_rect){ TILE(DT_CELL, moved).x, TILE(DT_CELL, moved).y - 20, 100, 20 };
        if (drag(ui, TILE(DT_CELL, moved), to, 0.5f, 0.4, "spacedrag-foot")) return true;
        box = ui_space_of(model_project(moved)) == 0 && in_space(0) == 1;
        cui_input_mouse_move(ui, 500, 200);
        ui_pref_set(PREF_DOCK_IDE, 1);
        at = yb_now(); phase = 18; break;
    }
    case 18:
        if (STILL_WAITING(TILE(DT_CELL, nth_in(few, 0)).w <= 0 || TILE(DT_CELL, nth_in(few, 0)).x > 1, at, 5)) return true;
        if (yb_now() - at < 1.2) break;
        moved = nth_in(few, 0);
        phase = 19; break;
    case 19:   /* the rail: an icon to the other space's first */
        drag_still = true;
        if (drag(ui, (cui_rect){ 0, TILE(DT_CELL, moved).y, 52, TILE(DT_CELL, moved).h }, (cui_rect){ 0, TILE(DT_CELL, nth_in(big, 0)).y, 52, TILE(DT_CELL, nth_in(big, 0)).h }, 0.5f, 0.5, "spacedrag-rail")) return true;
        rail = ui_space_of(model_project(moved)) == big && (nth_in(big, 0) == moved || nth_in(big, 1) == moved);   /* (the one aimed at moved aside: before it, or after) */
        ui_pref_set(PREF_DOCK_SPACES, 0);
        cui_input_mouse_move(ui, 500, 200);
        at = yb_now(); phase = 20; break;
    case 20:
        if (STILL_WAITING(TILE(DT_PROJECT, M.projects[0].id).w <= 0 || TILE(DT_PROJECT, M.projects[2].id).w <= 0, at, 5)) return true;
        if (yb_now() - at < 0.6) break;
        moved = M.projects[0].id;
        before = (int)ui_space_of(&M.projects[0]);
        phase = 21; break;
    case 21:   /* one strip: the third's place, its space as it was */
        drag_still = true;
        if (drag(ui, TILE(DT_PROJECT, M.projects[0].id == moved ? moved : 0), TILE(DT_PROJECT, M.projects[2].id), 0.5f, 0.3, "spacedrag-strip")) return true;
        stripped = M.projects[2].id == moved && ui_space_of(&M.projects[2]) == before;
        phase = 100; break;
    default:
        fprintf(stderr, "selftest: spacedrag into=%d placed=%d out=%d made=%d named=%d unmade=%d spaces=%d esc=%d box=%d rail=%d strip=%d\n",
                into, placed, out, made, named, unmade, spaces, esc, box, rail, stripped);
        selftest_done("YCODE_SELFTEST_SPACEDRAG");
    }
    #undef TILE
    return true;
}

/* SPACETIDY (SP6): ten projects in one folder, six in another, two alone: the Dock's hint; looked at: two groups, the rest
 * named; one renamed... made: 10 and 6, two in none, the hint gone for good; a folder added beside the six: that space
 * offered in the trust dialog */
static bool tidy_test(cui_ctx *ui) {
    static int phase, hint, groups, made, gone, beside;
    static double at;
    const char *dir = getenv("YCODE_SELFTEST_SPACETIDY");
    int tiles, n = 0;
    float w;
    bool handle, up = ui_dock_test_bottom(&tiles, &w, &handle);
    switch (phase) {
    case 0:
        add_projects(dir, "apps/ten-%02d", 10);
        add_projects(dir, "school/six-%02d", 6);
        add_projects(dir, "alone-%d/one", 2);
        ui_pref_set(PREF_DOCK_IDE, 2);
        ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
        at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(M.nprojects < 19, at, 30)) return true;
        if (yb_now() - at < 0.5) break;
        ui_dock_key_open(ui); at = yb_now(); phase = 2; break;
    case 2:
        if (STILL_WAITING(!up || !ui_dock_test_hint(), at, 5)) return true;
        if (yb_now() - at < 0.8) break;
        hint = 1;
        selftest_shot("spacetidy-hint");
        phase = 3; break;
    case 3: ui_space_tidy_open(); at = yb_now(); phase = 4; break;
    case 4:
        if (yb_now() - at < 0.5) break;
        groups = ui_space_test_dialog(&n) == 3 && n == 2;
        selftest_shot("spacetidy-preview");
        phase = 5; break;
    case 5: ui_space_test_tidy_ok(); at = yb_now(); phase = 6; break;
    case 6:
        if (STILL_WAITING(M.nspaces != 2 || in_space(space_named("school")) != 6, at, 5)) return true;
        made = in_space(space_named("apps")) == 10 && in_space(0) == 3;   /* (the test's own project too) */
        if (yb_now() - at < 0.5) break;
        gone = !ui_dock_test_hint();
        char p[1100];
        yb_snprintf(p, sizeof p, "%s/school/seven", dir);
        yb_fs_mkdirs(p, YB_FS_SHARED, NULL);
        beside = ui_space_beside(p) == space_named("school");
        ui_add_project_path(p);
        at = yb_now(); phase = 7; break;
    case 7:
        if (yb_now() - at < 0.5) break;
        selftest_shot("spacetidy-trust");
        phase = 8; break;
    case 8: ui_test_trust_ok(); at = yb_now(); phase = 9; break;
    case 9:
        if (STILL_WAITING(in_space(space_named("school")) != 7, at, 5)) return true;
        phase = 10; break;
    default:
        fprintf(stderr, "selftest: spacetidy hint=%d groups=%d made=%d gone=%d beside=%d in=%d\n", hint, groups, made, gone, beside, in_space(space_named("school")) == 7);
        selftest_done("YCODE_SELFTEST_SPACETIDY");
    }
    return true;
}

/* ---- the thread list ---- */

static bool press_at(cui_ctx *ui, cui_rect r, float fx) {   /* a press there with the pointer resting on it first; true while at it */
    static int step;
    static double at;
    if (r.w <= 0 && !step) return true;
    cui_request_wakeup(ui, 0);
    switch (step) {
    case 0: cui_input_mouse_move(ui, r.x + r.w * fx, r.y + r.h / 2); at = yb_now(); step = 1; return true;
    case 1: if (yb_now() - at < 0.1) return true; cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); step = 2; return true;
    case 2: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = yb_now(); step = 3; return true;
    default: if (yb_now() - at < 0.1) return true; step = 0; return false;
    }
}

static int threads_in(int64_t project) { int n = 0; for (int i = 0; i < M.nthreads; i++) n += M.threads[i]->project == project; return n; }
static ui_thread *thread_in(int64_t project, int nth) {
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == project && !nth--) return M.threads[i];
    return NULL;
}
static bool in_list(cui_rect r) { cui_rect v = ui_thread_list_test_view(NULL); return r.w > 0 && r.y >= v.y && r.y + r.h <= v.y + v.h; }
static int rows_in(int64_t project) { int n = 0; for (int i = 0; i < M.nthreads; i++) n += M.threads[i]->project == project && ui_thread_list_test_row(M.threads[i]->id, UI_ROW_LIST).w > 0; return n; }

/* SPACELIST (SP7): two spaces; seven threads in one project of the first, six in another, one waiting in the second. The
 * activity has them, a request once; a row for each to review, and the setting's number of the others (3, then 5), a level
 * in from their project, that from its space; a thread of another space opened from it: the list's space stays, the one
 * opened stays in it until left; the project's name under the title: its space chosen; a row pressed in another project
 * stays where it was; a section folded, alone with Alt; its "N more…" opens the rest; a search says the space; the request answered in the activity */
static bool list_test(cui_ctx *ui) {
    static int phase, acts, once, see, least, in, lower, stays, held, named, still, fold, alone, more, found, answered, chosen;
    static int64_t big, few, a, b, c, ask, went;
    static double at;
    static float was_y, gx, gy;
    static bool counted;
    float hx = 0, cx = 0;
    cui_rect part, head, r;
    int built = 0, made = 0, listed;
    char kind = 0;
    listed = ui_activity_test(&part, &head, &built, &made);
    switch (phase) {
    case 0:
        if (two_spaces(getenv("YCODE_SELFTEST_SPACELIST"), 12, &big, &few)) return true;
        ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
        ui_pref_set(PREF_BOTS, 0);
        a = id_at("/big/ycode-part-01"); b = id_at("/big/ycode-part-02"); c = id_at("/small/s-00");
        for (int i = 0; i < 7; i++) ui_cmd(CMD_NEW_THREAD, a, 0, "mock", "quick look at this", 0, 0);
        for (int i = 0; i < 6; i++) ui_cmd(CMD_NEW_THREAD, b, 0, "mock", "quick fix of that", 0, 0);
        ui_cmd(CMD_NEW_THREAD, c, 0, "mock", "write the file", 0, 0);
        at = yb_now(); phase = 1; break;
    case 1: {
        const ui_project *pa = model_project(a), *pb = model_project(b), *pc = model_project(c);
        ui_thread *t = thread_in(c, 0);
        if (STILL_WAITING(threads_in(a) < 7 || threads_in(b) < 6 || pa->sum_review != 7 || pb->sum_review != 6 || pc->sum_waiting < 1 || !t || !t->ask_seq, at, 60)) return true;
        if (!counted) { counted = true; at = yb_now(); }
        if (yb_now() - at < 0.8) break;
        ask = t->id;
        acts = pa->sum_more == 2 && pb->sum_more == 1 && listed == 11 && ui_activity_test_has(ask, &kind) && kind == 'w' && in_window(ui, part);
        once = ui_thread_list_test_row(ask, UI_ROW_ACT_WAIT).w > 0 && ui_thread_list_test_row(ask, UI_ROW_WAIT).w <= 0;
        see = rows_in(a) == 7 && rows_in(b) == 6;   /* (each to review: a row, whatever the setting) */
        selftest_shot("spacelist-all");
        phase = 42; break;
    }
    case 42: was_y = part.h; r = cui_get_rect(ui, cui_make_id(ui, "activity-grip")); gx = r.x + r.w / 2; gy = r.y + 1; cui_input_mouse_move(ui, gx, gy); phase = 43; break;
    case 43: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 44; break;
    case 44: cui_input_mouse_move(ui, gx, gy + 40); at = yb_now(); phase = 45; break;
    case 45:   /* the activity's top edge dragged down: so much lower */
        if (yb_now() - at < 0.2) break;
        lower = fabsf(was_y - 40 - part.h) < 1.5f;
        if (!lower) fprintf(stderr, "selftest: spacelist the activity %.0f, dragged 40 down %.0f\n", was_y, part.h);
        cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
        cui_input_mouse_move(ui, gx + 600, gy);
        M.activity_height = 0;
        for (int i = 0; i < M.nthreads; i++)   /* all of b's looked at, and a's but one */
            if (M.threads[i]->project == b || (M.threads[i]->project == a && M.threads[i] != thread_in(a, 0))) ui_cmd(CMD_THREAD_SEEN, 0, M.threads[i]->id, NULL, NULL, 1, 0);
        at = yb_now(); phase = 40; break;
    case 40:
        if (STILL_WAITING(model_project(a)->sum_review != 1 || model_project(b)->sum_review, at, 8)) return true;
        if (yb_now() - at < 0.5) break;
        least = rows_in(a) == 1 + 3 && rows_in(b) == 3;   /* three of those with nothing to see */
        ui_pref_set(PREF_THREADS_SHOWN, 5);
        at = yb_now(); phase = 41; break;
    case 41:
        if (yb_now() - at < 0.4) break;
        least = least && rows_in(a) == 1 + 5 && rows_in(b) == 5;
        ui_threadlist_test_indent(&hx, &cx);
        in = hx - ui_thread_list_test_view(NULL).x > 32 && cx - hx > 14;   /* a project a level in from its space, a thread from its project */
        selftest_shot("spacelist-five");
        ui_pref_set(PREF_THREADS_SHOWN, 3);
        at = yb_now(); phase = 2; break;
    case 2:
        ui_list_space_set(big);
        at = yb_now(); phase = 3; break;
    case 3:
        if (yb_now() - at < 0.4 || press_at(ui, ui_thread_list_test_row(ask, UI_ROW_ACT_WAIT), 0.3f)) return true;
        at = yb_now(); phase = 4; break;
    case 4:
        if (STILL_WAITING(M.selected != ask, at, 5)) return true;
        if (yb_now() - at < 0.4) break;
        stays = ui_list_space() == big;
        selftest_shot("spacelist-other");
        phase = 5; break;
    case 5:
        if (press_at(ui, ui_conversation_test_project(), 0.8f)) return true;
        at = yb_now(); phase = 6; break;
    case 6:
        if (STILL_WAITING(ui_list_space() != few || ui_thread_list_test_row(ask, UI_ROW_LIST).w <= 0, at, 5)) return true;
        named = 1;
        ui_list_space_set(big);
        went = 0;
        for (int i = 0; i < 7 && !went; i++) { ui_thread *t = thread_in(a, i); if (t && ui_thread_list_test_row(t->id, UI_ROW_ACT).w > 0) went = t->id; }   /* one to review, in the activity */
        if (!went) went = thread_in(a, 0)->id;
        ui_thread_list_test_open(went);
        at = yb_now(); phase = 7; break;
    case 7: {
        ui_thread *t = model_thread(went);
        if (STILL_WAITING(M.selected != went || t->unseen, at, 8)) return true;
        if (yb_now() - at < 0.6) break;
        held = ui_activity_test_has(went, &kind) && model_project(a)->sum_review == 0;   /* (looked at: no more to review, still listed) */
        went = 0;
        for (int i = 0; i < 6 && !went; i++) if (in_list(ui_thread_list_test_row(thread_in(b, i)->id, UI_ROW_LIST))) went = thread_in(b, i)->id;
        if (!went) { phase = 90; break; }
        was_y = ui_thread_list_test_row(went, UI_ROW_LIST).y;
        phase = 9; break;
    }
    case 9:
        if (press_at(ui, ui_thread_list_test_row(went, UI_ROW_LIST), 0.4f)) return true;
        at = yb_now(); phase = 10; break;
    case 10:
        if (STILL_WAITING(M.selected != went, at, 5)) return true;
        if (yb_now() - at < 0.7) break;
        still = fabsf(ui_thread_list_test_row(went, UI_ROW_LIST).y - was_y) < 1.1f;
        selftest_shot("spacelist-one");
        phase = 12; break;
    case 12:
        ui_list_space_set(UI_SPACES_ALL);
        ui_space_fold(big, false);
        at = yb_now(); phase = 13; break;
    case 13:   /* the first section's title */
        if (yb_now() - at < 0.4) break;
        r = ui_thread_list_test_section(big);
        if (!in_list(r) && yb_now() - at < 5) { point(ui, ui_thread_list_test_view(NULL)); cui_input_scroll(ui, 0, 3); cui_request_wakeup(ui, 0.05f); break; }   /* (scrolled off: back up) */
        phase = 14; break;
    case 14:
        if (press_at(ui, ui_thread_list_test_section(big), 0.4f)) return true;
        at = yb_now(); phase = 15; break;
    case 15:
        if (yb_now() - at < 0.5) break;
        fold = ui_space_folded(big) && !ui_space_folded(few) && rows_in(a) == 0;
        selftest_shot("spacelist-folded");
        phase = 16; break;
    case 16:
        cui_input_key(ui, CUI_KEY_F12, true, CUI_MOD_ALT);   /* (a key of no use, for its modifier) */
        if (press_at(ui, ui_thread_list_test_section(few), 0.4f)) return true;
        cui_input_key(ui, CUI_KEY_F12, false, 0);
        alone = ui_space_folded(big) && ui_space_folded(0) && !ui_space_folded(few);
        ui_space_fold(big, false);
        at = yb_now(); phase = 17; break;
    case 17:
        if (yb_now() - at < 0.4) break;
        ui_thread_list_test_more(a, "");
        at = yb_now(); phase = 18; break;
    case 18:
        if (STILL_WAITING(ui_thread_list_test_more_listed() != 7 - rows_in(a), at, 4)) return true;
        if (yb_now() - at < 0.4) break;
        more = 1;
        selftest_shot("spacelist-more");
        phase = 19; break;
    case 19: ui_thread_list_test_more(-1, NULL); at = yb_now(); phase = 20; break;
    case 20:
        if (yb_now() - at < 0.3) break;
        ui_thread_list_test_search("file"); at = yb_now(); phase = 21; break;
    case 21:
        if (yb_now() - at < 0.4) break;
        found = ui_thread_list_test_found() >= 1 && ui_thread_list_test_row(ask, UI_ROW_FOUND).w > 0;
        selftest_shot("spacelist-search");
        phase = 22; break;
    case 22:
        ui_thread_list_test_search("");
        phase = 23; at = yb_now(); break;
    case 23:   /* the choices, from the switch */
        if (yb_now() - at < 0.2 || press_at(ui, ui_thread_list_test_switch(), 0.2f)) return true;
        at = yb_now(); phase = 24; break;
    case 24:
        if (yb_now() - at < 0.5) break;
        chosen = ui_thread_list_test_choices();
        selftest_shot("spacelist-choices");
        phase = 25; break;
    case 25:
        cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); cui_input_key(ui, CUI_KEY_ESCAPE, false, 0);
        ui_thread_list_test_hover(ask);
        at = yb_now(); phase = 26; break;
    case 26:
        if (yb_now() - at < 0.5) break;
        selftest_shot("spacelist-ask");
        phase = 27; break;
    case 27: ui_thread_list_test_hover(0); ui_thread_list_test_answer(ask); at = yb_now(); phase = 28; break;
    case 28: {
        ui_thread *t = model_thread(ask);
        if (STILL_WAITING(!t || t->pending || model_project(c)->sum_waiting, at, 8)) return true;
        answered = 1;
        phase = 90; break;
    }
    default:
        fprintf(stderr, "selftest: spacelist acts=%d once=%d see=%d least=%d in=%d lower=%d stays=%d named=%d held=%d still=%d fold=%d alone=%d more=%d found=%d chosen=%d answered=%d\n",
                acts, once, see, least, in, lower, stays, named, held, still, fold, alone, more, found, chosen, answered);
        fprintf(stderr, "selftest: spacelist activity listed %d, built %d, put together %d times\n", listed, built, made);
        selftest_done("YCODE_SELFTEST_SPACELIST");
    }
    return true;
}

/* SPACEMENU (SP7): the IDE's project button with spaces made: 40 projects by space, only those in view built; a search,
 * Enter goes to the one found */
static bool menu_test(cui_ctx *ui) {
    static int phase, listed, some, found, went;
    static int64_t big, few;
    static double at;
    int built = 0, n = ui_sidebar_test_projects(&built);
    switch (phase) {
    case 0:
        if (two_spaces(getenv("YCODE_SELFTEST_SPACEMENU"), 30, &big, &few)) return true;
        ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
        M.sidebar_shown = true;
        at = yb_now(); phase = 1; break;
    case 1: if (yb_now() - at < 0.4) break; ui_sidebar_test_project_menu(); at = yb_now(); phase = 2; break;
    case 2:
        if (STILL_WAITING(!n, at, 5)) return true;
        if (yb_now() - at < 0.6) break;
        listed = n == 41 + 3;   /* (the test's own too), three titles */
        some = built > 4 && built < 24;
        selftest_shot("spacemenu");
        phase = 3; break;
    case 3: ui_sidebar_test_project_query("S-03"); at = yb_now(); phase = 4; break;
    case 4:
        if (yb_now() - at < 0.4) break;
        found = n == 2;
        selftest_shot("spacemenu-found");
        phase = 5; break;
    case 5: cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0); at = yb_now(); phase = 6; break;
    case 6:
        if (STILL_WAITING(!shown_is(project_at("/small/s-03")), at, 5)) return true;
        went = 1; phase = 7; break;
    default:
        fprintf(stderr, "selftest: spacemenu listed=%d some=%d found=%d went=%d\n", listed, some, found, went);
        selftest_done("YCODE_SELFTEST_SPACEMENU");
    }
    return true;
}

/* PANEDRAG (plan 27): with two bots, in each layout every edge between two of the sidebar's sections dragged by the
 * pointer: its section exactly so much higher, the others' heights kept; far past the bounds, the view still has its
 * least and nothing is out of the window; two clicks: as high as its rows again */
static bool pane_test(cui_ctx *ui) {
    static const struct { int layout; const char *grip, *body; int up; float *h; const char *shot; } E[] = {
        { LAYOUT_BENCH, "bots-grip", "bots-list", 0, &M.bots_height, "panes-bench" },
        { LAYOUT_BENCH, "groups-grip", "groups-list", 0, &M.groups_height, NULL },
        { LAYOUT_BENCH, "bench-threads-grip", "threads", 0, &M.bench_threads_height, NULL },
        { LAYOUT_BENCH, "outline-grip", "outline", 1, &M.outline_height, "panes-outline" },
        { LAYOUT_IDE, "bots-grip", "bots-list", 1, &M.bots_height, "panes-ide" },
        { LAYOUT_IDE, "groups-grip", "groups-list", 1, &M.groups_height, NULL },
        { LAYOUT_IDE, "threads-grip", "threads", 1, &M.threads_height, NULL },
        { LAYOUT_THREAD, "c-bots-grip", "bots-list", 0, &M.bots_height, "panes-thread" },
        { LAYOUT_THREAD, "c-groups-grip", "groups-list", 0, &M.groups_height, NULL },
    };
    enum { N = sizeof E / sizeof E[0] };
    static int phase, e, moved, kept, back, layout0;
    static float h0, gx, gy, by;
    static double at;
    if (e < N && phase >= 2) {
        cui_rect g = cui_get_rect(ui, cui_make_id(ui, E[e].grip)), b = cui_get_rect(ui, cui_make_id(ui, E[e].body));
        cui_vec2 win = cui_viewport_size(ui);
        cui_request_wakeup(ui, 0);
        switch (phase) {
        case 2:   /* the layout, once it stands still */
            if (yb_now() - at < 0.6) return true;
            if (!(g.h > 0 && b.h > 0)) { fprintf(stderr, "selftest: panedrag no grip %d (%.0f, %.0f)\n", e, g.h, b.h); at = yb_now(); phase = 9; return true; }
            h0 = b.h; gx = g.x + g.w * 0.3f; gy = g.y + g.h / 2;
            by = !strcmp(E[e].grip, "outline-grip") || !strcmp(E[e].grip, "threads-grip") || !strcmp(E[e].grip, "bench-threads-grip") ? -14 : 14;   /* px higher: down where they start at their most */
            cui_input_mouse_move(ui, gx, gy);
            phase = 3; return true;
        case 3: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 4; return true;
        case 4: cui_input_mouse_move(ui, gx, gy + (E[e].up ? -by : by)); at = yb_now(); phase = 5; return true;
        case 5:
            if (yb_now() - at < 0.2) return true;
            if (fabsf(b.h - (h0 + by)) < 1.5f && *E[e].h > 0) moved++;
            else fprintf(stderr, "selftest: panedrag %d h0=%.0f h=%.0f wanted %.0f (saved %.0f)\n", e, h0, b.h, h0 + by, *E[e].h);
            if (E[e].shot) selftest_shot(E[e].shot);
            cui_input_mouse_move(ui, gx, E[e].up ? 2 : win.y - 2);   /* as far as it goes */
            at = yb_now(); phase = 6; return true;
        case 6: {
            if (yb_now() - at < 0.3) return true;
            /* the status bar is where it was, and the sidebar's last part keeps its place over it */
            cui_rect st = cui_get_rect(ui, cui_make_id(ui, "sidebar-card")), view = cui_get_rect(ui, cui_make_id(ui, "tree"));
            bool ok = st.h > 0 && st.y + st.h <= win.y - KIT_STATUS + 1 && b.y + b.h <= win.y - KIT_STATUS + 1 && (E[e].layout == LAYOUT_THREAD || view.h >= 60);
            if (!ok && yb_now() - at < 1.5) return true;   /* (a jump of hundreds of px takes a few frames to settle) */
            if (yb_now() - at > 0.5) fprintf(stderr, "selftest: panedrag %d settled after %.2f s\n", e, yb_now() - at);
            if (ok) kept++;
            else fprintf(stderr, "selftest: panedrag %d bounds card=%.0f..%.0f body=%.0f..%.0f view=%.0f\n", e, st.y, st.y + st.h, b.y, b.y + b.h, view.h);
            cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
            cui_input_mouse_move(ui, gx, gy);   /* (the grip is elsewhere now: found again) */
            at = yb_now(); phase = 7; return true;
        }
        case 7:
            if (yb_now() - at < 0.6) return true;   /* (past a double click's time) */
            gx = g.x + g.w * 0.3f; gy = g.y + g.h / 2;
            cui_input_mouse_move(ui, gx, gy);
            at = yb_now(); phase = 20; return true;
        case 20: case 22: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase++; return true;
        case 21: case 23: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = phase == 21 ? 22 : 8; at = yb_now(); return true;
        case 8:
            if (yb_now() - at < 0.4) return true;
            if (*E[e].h == 0 && fabsf(b.h - h0) < 1.5f) back++;
            else fprintf(stderr, "selftest: panedrag %d two clicks: %.0f of %.0f (saved %.0f)\n", e, b.h, h0, *E[e].h);
            phase = 9; return true;
        default:
            *E[e].h = 0;
            if (++e < N) {
                ui_pref_set(PREF_LAYOUT, E[e].layout);
                M.outline_open = M.groups_panel_closed = !strcmp(E[e].grip, "outline-grip");   /* (a low window has no room to drag in with all of them open) */
            }
            at = yb_now(); phase = e < N ? 2 : 30; return true;
        }
    }
    switch (phase) {
    case 0:
        layout0 = ui_pref(PREF_LAYOUT);
        for (int i = 0; i < 2; i++) ui_cmd(CMD_BOT_CREATE, 0, 0, i ? "Second" : "First", "mock", 0, 0);
        for (int i = 0; i < 2; i++) ui_group_send(YC_GROUP_NEW, 0, i ? "Tools" : "Shop", &M.projects[0].id, 1, 0);
        at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(ui_bots_count() < 2 || ui_groups_count() < 2, at, 20)) return true;
        ui_pref_set(PREF_LAYOUT, E[0].layout);
        M.sidebar_shown = true; M.sidebar_view = VIEW_FILES; M.outline_open = false; M.threads_open = true;
        at = yb_now(); phase = 2; break;
    default:
        ui_pref_set(PREF_LAYOUT, layout0);
        fprintf(stderr, "selftest: panedrag moved=%d kept=%d back=%d of %d\n", moved, kept, back, (int)N);
        selftest_done("YCODE_SELFTEST_PANEDRAG");
    }
    return true;
}

/* ---- the Dock's live row ---- */

static int64_t the_group(void) { for (int i = 0; i < M.nprojects; i++) if (M.projects[i].group) return M.projects[i].id; return 0; }

/* that project at something, in the window's copy of its summary (the core sends none for it: nothing changes in it) */
static void at_work(int64_t project, const char *kinds, int minutes) {
    ui_project *p = model_project(project);
    if (!p) return;
    yb_buf b = { 0 };
    p->sum_error = p->sum_waiting = p->sum_running = p->sum_review = 0;
    for (int i = 0; kinds[i]; i++) {
        char line[120];
        int n = yb_snprintf(line, sizeof line, "%d\t%c\t%lld\tThread %d of it\n", 900100 + i, kinds[i], (long long)time(NULL) - 60 * (minutes + i) - 25, i + 1);
        yb_buf_append(&b, line, (size_t)n);
        *(kinds[i] == 'e' ? &p->sum_error : kinds[i] == 'w' ? &p->sum_waiting : kinds[i] == 'u' ? &p->sum_running : &p->sum_review) += 1;
    }
    free(p->sum_list);
    p->sum_list = b.len ? yb_buf_take(&b) : NULL;
    p->sum_ver++;
}

/* DOCKLIVE (SP9): a project group's thread runs while the Dock is shut: the handle counts it, and says it is done with a
 * green ring, once; one in a project waits: the other ring. The Dock: the one waiting before the one done, the projects
 * under them where they are with nothing going on; many: the rest behind the last chip, whose list shuts by Esc alone; a
 * chip goes to its thread, seen then, and the row goes. One strip: the group's dot in the handle, the row over the strip */
static bool live_test(cui_ctx *ui) {
    static int phase, quiet, counted, green, asked, order, still, many, wrapped, list, went, gone, dot, over, strip_went, nmore;
    static int64_t big, few, a, b, c, g, th, more_of[32];
    static double at;
    static float cell_y;
    int tiles, rings, pinged, count[5], group = -1, rest = 0, st = 0, kinds = ui_dock_test_handle(count, &group);
    float w;
    bool handle, up = ui_dock_test_bottom(&tiles, &w, &handle);
    cui_rect panel, r, r2;
    ui_dock_test_panel(ui, &panel, NULL);
    int chips = ui_dock_test_live(g, &r, &rest, &st);
    #define CELL(id) ui_dock_test_tile(DT_CELL, id)
    #define SOON(s) if (yb_now() - at < (s)) { cui_request_wakeup(ui, 0.05f); break; }
    switch (phase) {
    case 0:
        if (two_spaces(getenv("YCODE_SELFTEST_DOCKLIVE"), 12, &big, &few)) return true;
        ui_pref_set(PREF_DOCK_IDE, 2);
        ui_pref_set(PREF_DOCK_SPACES, 1);
        ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
        a = nth_in(big, 0); b = nth_in(big, 1); c = nth_in(few, 0);
        ui_group_new_open(a);
        ui_group_test_tick(b, true);
        ui_group_test_name("YDesktop");
        at = yb_now(); phase = 1; break;
    case 1: SOON(0.8); ui_group_test_ok(); at = yb_now(); phase = 2; break;
    case 2:
        g = the_group();
        if (STILL_WAITING(!g || !model_project(g)->nmembers || kinds, at, 20)) return true;
        SOON(0.5);
        ui_dock_key_open(ui); at = yb_now(); phase = 3; break;
    case 3:   /* nothing going on: no row, three quiet dots */
        if (STILL_WAITING(!up || CELL(c).w <= 0, at, 5)) return true;
        SOON(0.6);
        quiet = !chips && !kinds;
        cell_y = CELL(c).y;
        selftest_shot("docklive-none");
        phase = 4; break;
    case 4: ui_dock_key_open(ui); at = yb_now(); phase = 5; break;
    case 5:
        if (STILL_WAITING(up, at, 5)) return true;
        ui_dock_test_pings(); ui_dock_test_dones();
        ui_cmd(CMD_NEW_THREAD, g, 0, "mock", "quick rich markdown", 0, 0);
        at = yb_now(); phase = 6; break;
    case 6:
        if (STILL_WAITING(count[TILE_RUNNING] != 1, at, 20)) return true;
        counted = kinds == 1;
        at = yb_now(); phase = 7; break;
    case 7:
        if (STILL_WAITING(count[TILE_REVIEW] != 1 || count[TILE_RUNNING], at, 30)) return true;
        at = yb_now(); phase = 71; break;
    case 71:
        SOON(1.0);   /* (the ring comes DONE_SETTLE after) */
        rings = ui_dock_test_dones(); pinged = ui_dock_test_pings();
        green = rings == 1 && !pinged;
        if (!green) fprintf(stderr, "selftest: docklive a done one rang %d, a waiting one %d\n", rings, pinged);
        ui_cmd(CMD_NEW_THREAD, c, 0, "mock", "write the file", 0, 0);
        at = yb_now(); phase = 8; break;
    case 8:
        if (STILL_WAITING(count[TILE_WAITING] != 1, at, 30)) return true;
        SOON(1.0);
        rings = ui_dock_test_dones(); pinged = ui_dock_test_pings();
        asked = pinged == 1 && !rings;
        if (!asked) fprintf(stderr, "selftest: docklive then a done one rang %d, a waiting one %d\n", rings, pinged);
        selftest_shot("docklive-handle");
        phase = 9; break;
    case 9: ui_dock_key_open(ui); at = yb_now(); phase = 10; break;
    case 10:
        if (STILL_WAITING(!up || chips != 2 || r.w <= 0, at, 5)) return true;
        SOON(0.6);
        ui_dock_test_live(c, &r2, NULL, &tiles);
        order = r2.w > 0 && r2.x < r.x && tiles == TILE_WAITING && st == TILE_REVIEW && !rest;
        still = fabsf(CELL(c).y - cell_y) < 0.6f && r.y > panel.y && in_window(ui, panel);
        if (!still) fprintf(stderr, "selftest: docklive a cell at %.1f, was %.1f\n", CELL(c).y, cell_y);
        selftest_shot("docklive-two");
        phase = 11; break;
    case 11: {   /* many at once: more than a line of them, all there */
        static const char *const kinds_of[] = { "e", "ur", "r", "uu", "w", "r", "u", "ewurr", "u", "u" };
        for (int i = 0; i < 10; i++) at_work(nth_in(big, i + 1), kinds_of[i], 1 + i * 7);
        at = yb_now(); phase = 111; break;
    }
    case 111:
        if (STILL_WAITING(chips + rest != 12, at, 5)) return true;
        SOON(0.6);
        ui_dock_test_live(nth_in(big, 8), &r2, NULL, NULL);
        ui_dock_test_live(nth_in(big, 3), &r, NULL, NULL);
        wrapped = chips >= 10 && r.y > r2.y + 20 && fabsf(CELL(c).y - cell_y) < 0.6f;
        if (!wrapped) fprintf(stderr, "selftest: docklive wrapped rest=%d %.1f %.1f cell %.1f was %.1f\n", rest, r.y, r2.y, CELL(c).y, cell_y);
        selftest_shot("docklive-wrapped");
        phase = 112; break;
    case 112:
        for (int i = 0; i < M.nprojects; i++) {   /* more than its lines hold */
            ui_project *p = &M.projects[i];
            if (!p->group && !p->bot && !p->sum_list) { at_work(p->id, "u", 100 + i); more_of[nmore++ % 32] = p->id; }
        }
        at = yb_now(); phase = 12; break;
    case 12:
        if (STILL_WAITING(rest < 1, at, 5)) return true;
        SOON(0.6);
        ui_dock_test_live(-1, &r, NULL, NULL);
        ui_dock_test_live(nth_in(big, 8), &r2, NULL, &tiles);
        many = chips >= 1 && chips + rest == 12 + nmore && r2.w > 0 && tiles == TILE_ERROR && r.x + r.w <= panel.x + panel.w && fabsf(CELL(c).y - cell_y) < 0.6f && in_window(ui, panel);
        selftest_shot("docklive-many");
        phase = 13; break;
    case 13: ui_pref_set(PREF_THEME, 0); at = yb_now(); phase = 14; break;
    case 14: SOON(1.0); selftest_shot("docklive-many-light"); phase = 15; break;
    case 15:
        ui_dock_test_live(-1, &r, NULL, NULL);
        if (press_at(ui, r, 0.5f)) return true;
        at = yb_now(); phase = 16; break;
    case 16:
        if (STILL_WAITING(!ui_dock_test_live_list(), at, 5)) return true;
        SOON(0.5);
        selftest_shot("docklive-list-light");
        phase = 17; break;
    case 17: ui_pref_set(PREF_THEME, 1); at = yb_now(); phase = 18; break;
    case 18: SOON(0.8); selftest_shot("docklive-list"); phase = 19; break;
    case 19: esc_key(ui); at = yb_now(); phase = 20; break;
    case 20:
        if (STILL_WAITING(ui_dock_test_live_list(), at, 5)) return true;
        SOON(0.3);
        list = up;
        for (int i = 0; i < 10; i++) at_work(nth_in(big, i + 1), "", 0);
        for (int i = 0; i < nmore && i < 32; i++) at_work(more_of[i], "", 0);
        ui_dock_fold(big, true);
        at_work(nth_in(big, 3), "uur", 2);
        at = yb_now(); phase = 21; break;
    case 21:
        if (STILL_WAITING(chips != 3 || rest || r.w <= 0, at, 5)) return true;
        SOON(0.6);
        selftest_shot("docklive-folded");
        phase = 22; break;
    case 22:   /* the group's chip: to its thread, the Dock gone, the thread seen */
        if (press_at(ui, r, 0.4f)) return true;
        ui_dock_fold(big, false);
        at_work(nth_in(big, 3), "", 0);
        at = yb_now(); phase = 23; break;
    case 23: {
        const ui_thread *t = model_thread(M.selected);
        if (STILL_WAITING(up || !t || t->project != g || count[TILE_REVIEW], at, 10)) return true;
        went = 1;
        at_work(nth_in(big, 2), "wru", 5);
        ui_pref_set(PREF_DOCK_AT, 1);   /* (its picture on the message box) */
        at = yb_now(); phase = 231; break;
    }
    case 231: SOON(0.6); selftest_shot("docklive-notch"); phase = 232; break;
    case 232:
        ui_pref_set(PREF_DOCK_AT, 0);
        at_work(nth_in(big, 2), "", 0);
        ui_cmd(CMD_NEW_THREAD, g, 0, "mock", "slow words", 0, 0);
        cui_input_mouse_move(ui, 500, 200);
        at = yb_now(); phase = 24; break;
    case 24:
        if (STILL_WAITING(count[TILE_RUNNING] != 1, at, 30)) return true;
        gone = !count[TILE_REVIEW] && count[TILE_WAITING] == 1;
        ui_pref_set(PREF_DOCK_SPACES, 0);
        at = yb_now(); phase = 25; break;
    case 25:   /* one strip: the projects' dots, the group's after them */
        if (STILL_WAITING(group != TILE_RUNNING, at, 5)) return true;
        dot = !kinds;
        at_work(nth_in(big, 2), "r", 5);
        SOON(0.5);
        selftest_shot("docklive-strip-handle");
        phase = 26; break;
    case 26: ui_dock_key_open(ui); at = yb_now(); phase = 27; break;
    case 27: {
        cui_rect d = ui_dock_test_rect();
        if (STILL_WAITING(!up || r.w <= 0 || chips != 3, at, 5)) return true;
        SOON(0.8);
        over = r.y + r.h < d.y && in_window(ui, r) && st == TILE_RUNNING;
        for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == g && M.threads[i]->id != M.selected) th = M.threads[i]->id;
        selftest_shot("docklive-strip");
        phase = 28; break;
    }
    case 28:
        if (press_at(ui, r, 0.4f)) return true;
        at = yb_now(); phase = 29; break;
    case 29:
        if (STILL_WAITING(up || !th || M.selected != th, at, 5)) return true;
        strip_went = 1; phase = 100; break;
    default:
        fprintf(stderr, "selftest: docklive quiet=%d counted=%d green=%d asked=%d order=%d still=%d wrapped=%d many=%d list=%d went=%d gone=%d dot=%d over=%d strip=%d\n",
                quiet, counted, green, asked, order, still, wrapped, many, list, went, gone, dot, over, strip_went);
        fprintf(stderr, "selftest: docklive build_ms=%.3f\n", ui_dock_test_build_ms());
        selftest_done("YCODE_SELFTEST_DOCKLIVE");
    }
    #undef CELL
    #undef SOON
    return true;
}

/* PICKPROJ (docs/design/ui/surfaces.md): 49 projects in two spaces, chosen for a project group and gone to from the
 * project menu, by the pointer and the keyboard: only the rows in view built, a name typed found, a whole section ticked by
 * its title, one of them taken out, Escape clears the search and leaves the dialog, one space alone at the left (where it is
 * wide enough), more than a group takes said; in the menu the project shown is ticked once. Shots pickproj-many, -found, -full, -one */
static bool pick_test(cui_ctx *ui) {
    static int phase, few, found, group, some, esc, side, full, once, went;
    static double at;
    static int64_t to;
    const char *dir = getenv("YCODE_SELFTEST_PICKPROJ");
    const ui_project *p = project_at("/school/six-03");
    int built = 0, ticks = 0, rows = ui_projpick_test(&built, &ticks), n = ui_group_test_dialog(NULL);
    switch (phase) {
    case 0:
        add_projects(dir, "apps/app-%02d", 40);
        add_projects(dir, "school/six-%02d", 6);
        add_projects(dir, "alone-%d/one", 2);
        at = yb_now(); phase = 1; break;
    case 1: if (STILL_WAITING(M.nprojects < 49, at, 30)) return true; ui_space_tidy_open(); at = yb_now(); phase = 2; break;
    case 2: if (yb_now() - at < 0.5) break; ui_space_test_tidy_ok(); at = yb_now(); phase = 3; break;
    case 3:
        if (STILL_WAITING(M.nspaces != 2 || in_space(space_named("school")) != 6, at, 5)) return true;
        if (yb_now() - at < 0.6) break;
        ui_group_new_open(0); at = yb_now(); phase = 4; break;
    case 4:
        if (yb_now() - at < 0.8) break;
        few = rows == 52 && built > 4 && built < 32 && n == 0;   /* (49 and three titles) */
        selftest_shot("pickproj-many");
        phase = 5; break;
    case 5: if (press_at(ui, ui_projpick_test_at(UI_PROJPICK_FIELD, 0), 0.4f)) return true; at = yb_now(); phase = 22; break;   /* (from the name to the search) */
    case 22: if (yb_now() - at < 0.3) break; cui_input_text(ui, "six"); at = yb_now(); phase = 6; break;
    case 6: if (STILL_WAITING(rows != 7, at, 5)) return true; found = 1; ui_projpick_test_at(UI_PROJPICK_HEAD, space_named("school")); phase = 7; break;
    case 7: if (press_at(ui, ui_projpick_test_at(UI_PROJPICK_HEAD, space_named("school")), 0.4f)) return true; at = yb_now(); phase = 8; break;
    case 8: if (STILL_WAITING(n != 6, at, 5)) return true; group = 1; ui_projpick_test_at(UI_PROJPICK_ROW, p ? p->id : 0); at = yb_now(); phase = 9; break;
    case 9: if (yb_now() - at < 0.1 || press_at(ui, ui_projpick_test_at(UI_PROJPICK_ROW, p ? p->id : 0), 0.4f)) return true; at = yb_now(); phase = 10; break;
    case 10: if (STILL_WAITING(n != 5, at, 5)) return true; some = 1; selftest_shot("pickproj-found"); phase = 11; break;
    case 11: esc_key(ui); at = yb_now(); phase = 12; break;
    case 12: if (STILL_WAITING(rows != 52, at, 5)) return true; if (yb_now() - at < 0.4) break; esc = ui_group_test_dialog(NULL) == 5; ui_projpick_test_at(UI_PROJPICK_SIDE, space_named("apps")); at = yb_now(); phase = 13; break;
    case 13: {
        if (yb_now() - at < 0.2) break;
        cui_rect r = ui_projpick_test_at(UI_PROJPICK_SIDE, space_named("apps"));
        if (r.w > 0 && press_at(ui, r, 0.4f)) return true;
        at = yb_now(); phase = 14; break;
    }
    case 14:
        if (STILL_WAITING(rows != 41, at, 5)) return true;
        side = 1; ui_projpick_test_at(UI_PROJPICK_HEAD, space_named("apps")); at = yb_now(); phase = 15; break;
    case 15: if (yb_now() - at < 0.1 || press_at(ui, ui_projpick_test_at(UI_PROJPICK_HEAD, space_named("apps")), 0.4f)) return true; at = yb_now(); phase = 16; break;
    case 16: if (STILL_WAITING(n != YC_GROUP_MEMBERS, at, 5)) return true; if (yb_now() - at < 0.3) break; full = 1; selftest_shot("pickproj-full"); phase = 17; break;
    case 17: ui_group_test_close(); at = yb_now(); phase = 18; break;
    case 18: if (yb_now() - at < 0.5) break; ui_sidebar_test_project_menu(); at = yb_now(); phase = 19; break;
    case 19: if (yb_now() - at < 0.8) break; once = ticks == 1; selftest_shot("pickproj-one"); phase = 23; break;
    case 23: cui_input_text(ui, "six-03"); at = yb_now(); phase = 20; break;   /* (the shot is taken first) */
    case 20: if (STILL_WAITING(rows != 2, at, 5)) return true; to = p ? p->id : 0; cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0); at = yb_now(); phase = 21; break;
    case 21: {
        const ui_project *cur = model_current_project();
        if (STILL_WAITING(!to || !cur || cur->id != to, at, 5)) return true;
        went = 1;
        fprintf(stderr, "selftest: pickproj few=%d found=%d group=%d some=%d esc=%d side=%d full=%d once=%d went=%d\n", few, found, group, some, esc, side, full, once, went);
        selftest_done("YCODE_SELFTEST_PICKPROJ");
    }
    }
    return true;
}

bool selftest_spaces(cui_ctx *ui) {
    if (selftest_shooting()) return false;
    if (getenv("YCODE_SELFTEST_PROJJUMP")) return jump_test(ui);
    if (getenv("YCODE_SELFTEST_SPACEDOCK")) return dock_test(ui);
    if (getenv("YCODE_SELFTEST_DOCKLIVE")) return live_test(ui);
    if (getenv("YCODE_SELFTEST_SPACETIDY")) return tidy_test(ui);
    if (getenv("YCODE_SELFTEST_SPACEDRAG")) return drag_test(ui);
    if (getenv("YCODE_SELFTEST_SPACELIST")) return list_test(ui);
    if (getenv("YCODE_SELFTEST_SPACEMENU")) return menu_test(ui);
    if (getenv("YCODE_SELFTEST_PANEDRAG")) return pane_test(ui);
    if (getenv("YCODE_SELFTEST_PICKPROJ")) return pick_test(ui);
    return false;
}
