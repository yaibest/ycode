/* What ycode gives YKit's editor (ykit/editor_host.h): its words, its shortcuts and settings, the project's data from
 * the core (the file index, a folder's listing, the checkers' problems, git's marks), and ycode's own pieces of the
 * editor (park.c, links.c, blame.c, edmenu.c, nav.c). And the binding: the panes' editor views (files.c, view.c). */
#include "ui/editor/editor_internal.h"

/* ---- words: a message's name ("editor-find") to its id, once per name (the names are the editor's literals: the
 * same address each time, so a small table by address) ---- */
#define WORD_SLOTS 256   /* the editor's names (about 80): a full table looks the name up each time (yc_tr_find) */
static struct { const char *name; int id; } words[WORD_SLOTS];

static int word_id(const char *name) {
    size_t h = ((uintptr_t)name >> 3) % WORD_SLOTS;
    for (int k = 0; k < WORD_SLOTS; k++, h = (h + 1) % WORD_SLOTS) {
        if (words[h].name == name) return words[h].id;
        if (!words[h].name) {
            words[h].name = name;
            return words[h].id = yc_tr_find(name);
        }
    }
    return yc_tr_find(name);
}

static const char *word(const char *name, int n, const kit_word_arg *args) {
    int id = word_id(name);
    if (id < 0) return NULL;
    return n ? yc_tr_rot(id, n, (const yc_targ *)args) : yc_tr(id);   /* (kit_word_arg is yc_targ's layout) */
}

/* ---- the editor's commands and their shortcuts (keys.c): in the order they are matched ---- */
static const struct { int cmd, key; } CMDS[] = {
    { KIT_ED_SELECT_NEXT, UI_K_SELECT_NEXT }, { KIT_ED_FOLD, UI_K_FOLD }, { KIT_ED_UNFOLD, UI_K_UNFOLD },
    { KIT_ED_SELECT_ALL, UI_K_SELECT_ALL }, { KIT_ED_COPY_REFERENCE, UI_K_COPY_REFERENCE }, { KIT_ED_COPY, UI_K_COPY },
    { KIT_ED_CUT, UI_K_CUT }, { KIT_ED_PASTE, UI_K_PASTE }, { KIT_ED_BOOKMARK, UI_K_BOOKMARK }, { KIT_ED_BOOKMARKS, UI_K_BOOKMARKS },
    { KIT_ED_UNDO, UI_K_UNDO }, { KIT_ED_REDO, UI_K_REDO }, { KIT_ED_SAVE, UI_K_SAVE }, { KIT_ED_FORMAT, UI_K_FORMAT },
    { KIT_ED_REPLACE, UI_K_REPLACE }, { KIT_ED_FIND, UI_K_FIND }, { KIT_ED_DEFINITION, UI_K_DEFINITION }, { KIT_ED_USAGES, UI_K_USAGES },
    { KIT_ED_NEXT_PROBLEM, UI_K_NEXT_PROBLEM }, { KIT_ED_PREV_PROBLEM, UI_K_PREV_PROBLEM }, { KIT_ED_COMMENT, UI_K_COMMENT },
    { KIT_ED_RENAME, UI_K_RENAME }, { KIT_ED_SUGGEST, UI_K_SUGGEST }, { KIT_ED_BLOCK_COMMENT, UI_K_BLOCK_COMMENT },
    { KIT_ED_TRANSLATE_SEL, UI_K_TRANSLATE_SEL },
};
#define NCMDS ((int)(sizeof CMDS / sizeof CMDS[0]))

static int command(int mods, cui_key key) {
    static int among[NCMDS];
    if (!among[0]) for (int i = 0; i < NCMDS; i++) among[i] = CMDS[i].key;
    int k = ui_key_match(mods, key, among, NCMDS);
    for (int i = 0; i < NCMDS; i++) if (CMDS[i].key == k) return CMDS[i].cmd;
    return KIT_ED_NONE;
}

static int keys(int cmd) {
    if (cmd == KIT_ED_COMMANDS) return UI_K_COMMANDS;
    for (int i = 0; i < NCMDS; i++) if (CMDS[i].cmd == cmd) return CMDS[i].key;
    return 0;
}

static int pref(int which) {
    static const int P[KIT_EDP_COUNT] = {
        [KIT_EDP_AUTO_CLOSE] = PREF_AUTO_CLOSE, [KIT_EDP_CONTINUE_COMMENTS] = PREF_CONTINUE_COMMENTS, [KIT_EDP_PROBLEMS] = PREF_PROBLEMS,
        [KIT_EDP_PROBLEM_HINTS] = PREF_PROBLEM_HINTS, [KIT_EDP_SELECTION_SPACES] = PREF_SELECTION_SPACES, [KIT_EDP_STICKY] = PREF_STICKY,
        [KIT_EDP_SUGGEST] = PREF_SUGGEST, [KIT_EDP_WORD_COMPLETE] = PREF_WORD_COMPLETE,
    };
    return which >= 0 && which < KIT_EDP_COUNT ? ui_pref(P[which]) : 0;
}

static void toast(const char *text, int tone) {
    yb_replace(&M.toast_text, text);
    M.toast_tone = tone;
}

/* ---- the project's data, from the core's resources (borrowed for the frame) ---- */
static const kit_ed_index *file_index(int64_t root, uint64_t *ver) {
    static kit_ed_index ix;
    const ui_paths *p = model_file_index(root, YC_PRIO_VISIBLE, ver);
    if (!p) return NULL;
    ix.p = (const char *const *)p->p;
    ix.n = p->n;
    ix.nfiles = p->nfiles;
    return &ix;
}

static const yb_problem *problems(int64_t root, const char *path, int *n) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_PROBLEMS, root, 0, path }, YC_PRIO_VISIBLE);
    const ui_problems *ps = r ? r->data : NULL;
    if (!ps || r->state != RS_READY) return NULL;
    *n = ps->n;
    return ps->p;
}

static bool dir(int64_t root, const char *path, kit_ed_dir *out, uint64_t *ver) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_DIR, root, 0, path }, YC_PRIO_VISIBLE);
    const ui_dir *d = r ? r->data : NULL;
    *ver = r ? r->ver : 0;
    if (!d) return false;
    out->names = d->names;
    out->dirs = d->dirs;
    out->ignored = d->ignored;
    out->n = d->n;
    return true;
}

static const cui_line_mark *marks(int64_t root, const char *path, bool idle, int *n) {
    const ui_marks *m = model_marks(root, path, idle ? YC_PRIO_BACKGROUND : YC_PRIO_VISIBLE);
    if (!m) return NULL;
    *n = m->n;
    return m->m;
}

static void save_file(int64_t root, const char *path, const char *text, size_t n) {
    ui_cmd(CMD_SAVE_FILE, 0, root, path, text, (int)n, 0);
}

static bool goto_take(int *line, int *at, int *len) {
    if (M.files.goto_line <= 0) return false;
    *line = M.files.goto_line;
    *at = M.files.goto_at;
    *len = M.files.goto_len;
    M.files.goto_line = M.files.goto_at = M.files.goto_len = 0;
    return true;
}

static int sync_visible(int64_t root, const char *path) { return doc_sync(root, path, YC_PRIO_VISIBLE); }

void ui_editor_host_install(void) {
    kit_editor_host h = {
        .word = word, .command = command, .keys = keys, .pref = pref,
        .size = &ui_code_font, .line = &ui_code_line, .line_top = ui_line_top, .toast = toast,
        .syn_set = ui_syn_set, .syn_detect = ui_syn_detect, .syn_hold = ui_syn_hold, .syn_drop = ui_syn_drop,
        .file_index = file_index, .problems = problems, .dir = dir, .marks = marks, .epoch = ui_res_epoch,
        .save = save_file, .translate = ui_seltr_open, .translate_in = YC_SELTR_IN, .navigate = ui_nav_find, .nav_shown = ui_nav_shown,
        .testing = getenv("YCODE_SELFTEST") != NULL,   /* steady: tools/shot-diff.sh's and tools/scene-shots.sh's pictures */
        .steady_caret = getenv("YCODE_SELFTEST_LAYOUTSHOTS") || getenv("YCODE_SELFTEST_KITSHOTS"), .open_query = ui_picker_open_query,
        .follow_link = yc_ed_follow_link, .link_at = yc_ed_link_at, .links_frame = yc_ed_links_frame, .blame_text = yc_ed_blame_text,
        .fix_problems = yc_ed_fix_problems, .ask_agent = yc_ed_ask_agent, .format_doc = yc_ed_format_doc,
        .backup_tick = yc_ed_backup_tick, .put_away = yc_ed_put_away,
        .icon_folder = ui_icon_folder, .icon_file = ui_icon_file, .icon_symbol = ui_icon_symbol,
        .goto_take = goto_take, .doc_sync = sync_visible,
    };
    kit_editor_set_host(&h);
}

/* ---- the binding: the panes' editor views ---- */
void ui_editor_view(cui_ctx *ui, int64_t root) { kit_editor_view(ui, root, M.files.path, false); }

void ui_editor_view_idle(cui_ctx *ui, const ui_tab *tab) {
    if (kit_editor_view(ui, tab->root, tab->path, true) >= 0) return;   /* every pane reads and follows its own file */
    const char *slash = tab->path ? strrchr(tab->path, '/') : NULL;
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
        kit_text(ui, slash ? slash + 1 : tab->path ? tab->path : "", .tone = KIT_TONE_DIM);
    }
}
