/* The self tests of batch 23, spaces (docs/design/product/spaces.md; tests/run.sh runs each): one a variable
 * YCODE_SELFTEST_<NAME>, its value a folder the projects are made in. selftest.c calls selftest_spaces each frame. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

bool selftest_spaces(cui_ctx *ui) {
    if (selftest_shooting()) return false;
    if (getenv("YCODE_SELFTEST_PROJJUMP")) return jump_test(ui);
    return false;
}
