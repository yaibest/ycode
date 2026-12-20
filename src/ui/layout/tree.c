/* tree.h: a layout's tree built (batch 14 L5). */
#include "ui/ui_internal.h"
#include "ui/layout/tree.h"
#include <string.h>

#define PROBES 16   /* nodes counted for the self tests; past it, not counted */
static struct { const char *id; int n; } probes[PROBES];

static void count(const char *id) {
    if (!id) return;
    for (int i = 0; i < PROBES; i++) {
        if (probes[i].id == id || (probes[i].id && !strcmp(probes[i].id, id))) { probes[i].n++; return; }
        if (!probes[i].id) { probes[i].id = id; probes[i].n = 1; return; }
    }
}

int ui_layout_test_built(const char *id) {
    for (int i = 0; i < PROBES && probes[i].id; i++)
        if (!strcmp(probes[i].id, id)) { int n = probes[i].n; probes[i].n = 0; return n; }
    return 0;
}

static void kids(cui_ctx *ui, const ui_lnode *n) {
    for (int i = 0; i < UI_LNODE_KIDS && n->kids[i]; i++) ui_layout_build(ui, n->kids[i]);
}

void ui_layout_build(cui_ctx *ui, const ui_lnode *n) {
    if (!n) return;
    count(n->id);
    switch (n->kind) {
    case LN_SEQ: kids(ui, n); break;
    case LN_BOX: {
        cui_box b = { .width = CUI_FILL, .height = CUI_FILL };
        if (n->box) n->box(ui, &b);
        cui_box_begin(ui, &b);
        kids(ui, n);
        cui_box_end(ui);
        break;
    }
    case LN_SPLIT: {
        kit_split_opts o;
        memset(&o, 0, sizeof o);
        if (n->split) n->split(ui, &o);
        kit_split_info info;
        kit_split_begin(ui, &o, &info);
        for (int k = 0; k < 2; k++) {
            int p = info.floating ? 1 - k : k;   /* floating: the part under it first */
            if (kit_split_part(ui, p)) { ui_layout_build(ui, n->kids[p]); kit_split_part_end(ui); }
        }
        kit_split_end(ui);
        break;
    }
    case LN_SECTION: {
        kit_stack_section s;
        memset(&s, 0, sizeof s);
        if (n->section) n->section(ui, &s);
        if (!s.shown_id && !s.hidden && !s.gap_after) {
            if (kit_stack_section_begin(ui, &s)) { ui_layout_build(ui, n->kids[0]); kit_stack_section_end(ui); }
        } else if (kit_stack_section_shown_begin(ui, &s)) {   /* (one that may be absent: folded in and out whole) */
            if (kit_stack_section_begin(ui, &s)) { ui_layout_build(ui, n->kids[0]); kit_stack_section_end(ui); }
            kit_stack_section_shown_end(ui, &s);
        }
        break;
    }
    case LN_LEAF: if (n->leaf) n->leaf(ui); break;
    case LN_GAP: cui_gap(ui, n->gap); break;
    }
}
