/* Quick open (⌘P): a card over the main area that finds a file of the thread's
 * folder by a fuzzy match of its path (fuzzy.c), goes to a line with
 * ":<number>", and to a symbol of the open file with "@<name>" (Winc's go to
 * symbol), to a project with "#<name>" (batch 23; with no prefix up to three
 * matching projects are listed after the files); ">" runs a command (the command palette, ⇧⌘P), its name matched the
 * same way. Up and down choose, Enter opens (a tab that stays), Esc closes.
 *
 * Winc's (https://github.com/DEEIX-AI/Winc, crates/winc-app/src/app/workspace/picker.rs,
 * layout.rs, theme.rs, Apache-2.0): 560 wide (48 less than the editor at
 * most), 8 under the top bar, centered; the bar 36 high (a magnifier on the
 * files' icon line, the query from 40, the count at the right) over a line,
 * then rows of 24, at most 10, 6 of padding; the chosen row in the neutral
 * selection, the letters the query matched in the accent; with no query, the
 * files opened last first, the first marked "Recently opened". The card grows
 * in from 95% and fades in over 220 ms, and fades out over 150 ms
 * (animation.rs dialog_curve, DIALOG_IN and DIALOG_OUT). */
#include "os/menubar.h"
#include "os/wake.h"
#include "ui/ui_internal.h"
#include "ui/views/dock_internal.h"
#include "ui/servers.h"
#include "ui/desk/desk.h"
#include "ui/desk/rtools.h"
#include "proto/link.h"
#include "text/fuzzy.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#define PICKER_W 560.0f
#define PICKER_ROW 24.0f
#define PICKER_PAD 6.0f
#define PICKER_ROWS 10
#define DIALOG_IN 0.22f
#define DIALOG_OUT 0.15f
#define PICKER_ICON_X 14.0f
#define PICKER_TEXT_X 40.0f
#define RECENT_MAX 10
#define PICKER_PROJECTS 3   /* projects listed after the files a plain query matches */


static struct {
    bool open, focus;
    char query[256];
    int sel;
    int hits[PICKER_ROWS];
    int nhits;
    char last[256];        /* the query the hits are for */
    uint64_t last_ver;     /* the index version they are for */
    int scan_at;           /* U9: how far a large index is scored for this query (its best so far shown), -1 done */
    long best[PICKER_ROWS];
    char needle[256];
    size_t nq;
    kit_clock in, out;      /* growing in; fading out once closed (out.duration 0: not) */
    int recent;            /* hits from the recent files, at the top (no query) */
    int64_t proj[PICKER_ROWS];   /* projects (ids): "#"'s rows, or the ones after the files */
    int nproj;
    bool has_keys;         /* the query field has the keyboard (self test) */
} P;

/* the files opened last, newest first (tabs.c tells), for the picker with no query */
static float last_opacity, last_scale;   /* the card as drawn last (self test) */
static int drawn_frames;
static char *recent_files[RECENT_MAX];
static int nrecent;

void ui_picker_note_opened(const char *path) {
    if (!path) return;
    int at = nrecent;
    for (int i = 0; i < nrecent; i++) if (!strcmp(recent_files[i], path)) at = i;
    char *keep = at < nrecent ? recent_files[at] : yb_strdup(path);
    if (at == nrecent && nrecent == RECENT_MAX) { free(recent_files[RECENT_MAX - 1]); at = RECENT_MAX - 1; }
    else if (at == nrecent) nrecent++;
    memmove(&recent_files[1], &recent_files[0], sizeof *recent_files * (size_t)at);
    recent_files[0] = keep;
}

/* close, fading out (Winc's DIALOG_OUT) */
static void picker_close(cui_ctx *ui) {
    if (!P.open) return;
    P.open = false;
    P.out = kit_clock_start(ui, DIALOG_OUT);
}

/* ---- the command palette ---- */

static void c_new_thread(cui_ctx *ui) { (void)ui; ui_project *p = model_current_project(); if (p) ui_new_thread(p->id, false); }
static void c_new_worktree(cui_ctx *ui) { (void)ui; ui_project *p = model_current_project(); if (p) ui_new_thread(p->id, true); }
static void c_add_project(cui_ctx *ui) { (void)ui; ui_add_project(); }
static void c_new_bot(cui_ctx *ui) { (void)ui; ui_new_bot(); }
static void c_export(cui_ctx *ui) { (void)ui; ui_export_thread(model_thread(M.selected)); }
static void c_bot_automations(cui_ctx *ui) {   /* the current project's bot, else the first bot */
    (void)ui;
    const ui_project *p = model_current_project();
    if (p && p->bot) ui_bot_automations(p->bot);
    else if (M.nbots) ui_bot_automations(M.bots[0].id);
    else ui_new_bot();
}
static void c_import(cui_ctx *ui) { (void)ui; ui_import_open(); }
static void c_quit_all(cui_ctx *ui) { (void)ui; ui_quit_all(); }
static void c_end_core(cui_ctx *ui) { (void)ui; yc_link_end_core(); }
static void c_switch_project(cui_ctx *ui) { ui_picker_open_query(ui, "#"); }
static void c_group_new(cui_ctx *ui) { (void)ui; ui_group_new_open(0); }
static void c_space_new(cui_ctx *ui) { (void)ui; if (M.spaces_known) ui_space_new_open(0); }
static void c_space_tidy(cui_ctx *ui) { (void)ui; ui_space_tidy_open(); }
static void c_last_project(cui_ctx *ui) { (void)ui; ui_project_go_back(); }
static void c_go_to_file(cui_ctx *ui) { ui_picker_open(ui); }
static void c_find_in_files(cui_ctx *ui) { (void)ui; M.sidebar_view = VIEW_SEARCH; M.sidebar_shown = true; ui_search_focus(); }
static void c_sidebar(cui_ctx *ui) { (void)ui; M.sidebar_shown = !M.sidebar_shown; }
static void c_terminal(cui_ctx *ui) { (void)ui; int64_t r = ui_term_root(); if (r) ui_toggle_terminal(r); }
static void c_desk(cui_ctx *ui) { (void)ui; ui_desk_toggle(); }
static void c_remote_files(cui_ctx *ui) { (void)ui; ui_rtools_open(RTOOLS_FILES); }
static void c_remote_ports(cui_ctx *ui) { (void)ui; ui_rtools_open(RTOOLS_PORTS); }
static void c_split(cui_ctx *ui) { (void)ui; ui_split_active(); }
static void c_close_tab(cui_ctx *ui) { (void)ui; if (M.active_tab >= 0) ui_tab_close(M.active_tab); }
static void c_back(cui_ctx *ui) { (void)ui; ui_nav_back(); }
static void c_forward(cui_ctx *ui) { (void)ui; ui_nav_forward(); }
static void c_threads(cui_ctx *ui) { (void)ui; if (ui_lay()->threads_key_sidebar) M.sidebar_shown = !M.sidebar_shown; else ui_toggle_threads(); }
static void c_layout_ide(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_LAYOUT, LAYOUT_IDE); }
static void c_layout_thread(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD); }
static void c_layout_bench(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_LAYOUT, LAYOUT_BENCH); }
static void c_view_files(cui_ctx *ui) { ui_set_view(ui, VIEW_FILES); }
static void c_view_search(cui_ctx *ui) { ui_set_view(ui, VIEW_SEARCH); }
static void c_view_git(cui_ctx *ui) { ui_set_view(ui, VIEW_GIT); }
static void c_save(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_SAVE); }
static void c_find(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_FIND); }
static void c_replace(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_REPLACE); }
static void c_comment(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_COMMENT); }
static void c_fold(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_FOLD); }
static void c_unfold(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_UNFOLD); }
static void c_definition(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_DEFINITION); }
static void c_usages(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_USAGES); }
static void c_select_next(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_SELECT_NEXT); }
static void c_bookmark(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_BOOKMARK); }
static void c_bookmarks(cui_ctx *ui) { ui_picker_open_query(ui, "*"); }
static void c_format(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_FORMAT); }
static void c_compact(cui_ctx *ui) { (void)ui; ui_compact(ui_shown_thread()); }
static void c_copy_reference(cui_ctx *ui) { (void)ui; kit_editor_run(KIT_EDR_COPY_REFERENCE); }
static void c_light(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_THEME, 0); }
static void c_dark(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_THEME, 1); }
static void c_system(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_THEME, 2); }
static void c_settings(cui_ctx *ui) { (void)ui; ui_settings_open(-1); }
static void c_zoom_in(cui_ctx *ui) { (void)ui; ui_zoom_step(1); }
static void c_zoom_out(cui_ctx *ui) { (void)ui; ui_zoom_step(-1); }
static void c_zoom_reset(cui_ctx *ui) { (void)ui; ui_zoom_step(0); }
static void c_whats_new(cui_ctx *ui) { (void)ui; ui_whatsnew_open(); }
static void c_usage(cui_ctx *ui) { (void)ui; ui_usage_page_part(0); ui_settings_open(SET_PAGE_USAGE); }   /* batch 13 */
static void c_caret_off(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_CARET, 0); }
static void c_caret_snappy(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_CARET, 1); }
static void c_caret_gliding(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_CARET, 2); }
static void c_env_switch(cui_ctx *ui) { (void)ui; ui_env_open_list(); }      /* batch 9 */
static void c_env_connect(cui_ctx *ui) { (void)ui; ui_env_open_connect(); }
static void c_servers(cui_ctx *ui) { (void)ui; ui_servers_show(NULL); ui_settings_open(SET_PAGE_SERVERS); }   /* plan 22 */
static void c_server_connect(cui_ctx *ui) { (void)ui; ui_server_connect_open(); }
static void c_server_files(cui_ctx *ui) { (void)ui; ui_server_files_choose(); }
static void c_agents(cui_ctx *ui) { (void)ui; ui_cmd(CMD_REFRESH_AGENTS, 0, 0, NULL, NULL, 0, 0); }
/* plan 24: in a Markdown file; the palette only */
static void c_md_bold(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_BOLD); }
static void c_md_italic(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_ITALIC); }
static void c_md_code(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_CODE); }
static void c_md_strike(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_STRIKE); }
static void c_md_link(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_LINK); }
static void c_md_image(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_IMAGE); }
static void c_md_plain(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_PLAIN); }
static void c_md_h1(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_H1); }
static void c_md_h2(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_H2); }
static void c_md_h3(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_H3); }
static void c_md_h4(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_H4); }
static void c_md_h5(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_H5); }
static void c_md_h6(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_H6); }
static void c_md_quote(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_QUOTE); }
static void c_md_bullet(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_BULLET); }
static void c_md_ordered(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_ORDERED); }
static void c_md_task(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_TASK); }
static void c_md_code_block(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_CODE_BLOCK); }
static void c_md_table(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_TABLE); }
static void c_md_rule(cui_ctx *ui) { (void)ui; ui_md_run(UI_MD_RULE); }

enum { MG_NONE, MG_FILE, MG_EDIT, MG_VIEW, MG_GO, MG_THREAD, MG_COUNT, MG_MARKDOWN };   /* the macOS menu each is in (L7; ui_menubar_frame); MG_MARKDOWN: none, and only while a Markdown file is written in */

static const struct { int name; int keys; void (*run)(cui_ctx *); int group; } commands[] = {   /* keys: the shortcut table's (keys.c), UI_K_NONE none */
    { TR_cmd_new_thread, UI_K_NEW_THREAD, c_new_thread, MG_FILE },
    { TR_chat_compact_now, UI_K_NONE, c_compact, MG_THREAD },
    { TR_cmd_new_worktree, UI_K_NONE, c_new_worktree, MG_FILE },
    { TR_cmd_add_project, UI_K_NONE, c_add_project, MG_FILE },
    { TR_cmd_group_new, UI_K_NONE, c_group_new, MG_FILE },
    { TR_cmd_space_new, UI_K_NONE, c_space_new, MG_FILE },
    { TR_cmd_space_tidy, UI_K_NONE, c_space_tidy, MG_FILE },
    { TR_cmd_new_bot, UI_K_NONE, c_new_bot, MG_FILE },
    { TR_cmd_export, UI_K_NONE, c_export, MG_FILE },
    { TR_cmd_bot_automations, UI_K_NONE, c_bot_automations, MG_THREAD },
    { TR_cmd_import_sessions, UI_K_NONE, c_import, MG_FILE },
    { TR_cmd_quit_all, UI_K_NONE, c_quit_all, MG_FILE },
    { TR_cmd_end_core, UI_K_NONE, c_end_core, MG_FILE },
    { TR_cmd_go_to_file, UI_K_GO_TO_FILE, c_go_to_file, MG_GO },
    { TR_cmd_switch_project, UI_K_NONE, c_switch_project, MG_GO },
    { TR_cmd_last_project, UI_K_LAST_PROJECT, c_last_project, MG_GO },
    { TR_cmd_find_in_files, UI_K_FIND_IN_FILES, c_find_in_files, MG_GO },
    { TR_cmd_sidebar, UI_K_NONE, c_sidebar, MG_VIEW },
    { TR_cmd_terminal, UI_K_TERMINAL, c_terminal, MG_VIEW },
    { TR_cmd_desk, UI_K_DESK, c_desk, MG_VIEW },
    { TR_cmd_remote_files, 0, c_remote_files, MG_VIEW },
    { TR_cmd_remote_ports, 0, c_remote_ports, MG_VIEW },
    { TR_cmd_split, UI_K_SPLIT, c_split, MG_VIEW },
    { TR_cmd_close_tab, UI_K_CLOSE_TAB, c_close_tab, MG_FILE },
    { TR_cmd_back, UI_K_BACK, c_back, MG_GO },
    { TR_cmd_forward, UI_K_FORWARD, c_forward, MG_GO },
    { TR_cmd_threads, UI_K_THREADS, c_threads, MG_GO },
    { TR_cmd_layout_ide, UI_K_NONE, c_layout_ide, MG_VIEW },
    { TR_cmd_layout_thread, UI_K_NONE, c_layout_thread, MG_VIEW },
    { TR_cmd_layout_bench, UI_K_NONE, c_layout_bench, MG_VIEW },
    { TR_cmd_view_files, UI_K_VIEW_FILES, c_view_files, MG_VIEW },
    { TR_cmd_view_search, UI_K_VIEW_SEARCH, c_view_search, MG_VIEW },
    { TR_cmd_view_git, UI_K_VIEW_GIT, c_view_git, MG_VIEW },
    { TR_cmd_save, UI_K_SAVE, c_save, MG_FILE },
    { TR_cmd_find, UI_K_FIND, c_find, MG_EDIT },
    { TR_cmd_replace, UI_K_REPLACE, c_replace, MG_EDIT },
    { TR_cmd_comment, UI_K_COMMENT, c_comment, MG_EDIT },
    { TR_cmd_fold, UI_K_FOLD, c_fold, MG_EDIT },
    { TR_cmd_unfold, UI_K_UNFOLD, c_unfold, MG_EDIT },
    { TR_cmd_definition, UI_K_DEFINITION, c_definition, MG_GO },
    { TR_cmd_usages, UI_K_USAGES, c_usages, MG_GO },
    { TR_cmd_select_next, UI_K_SELECT_NEXT, c_select_next, MG_EDIT },
    { TR_cmd_bookmark, UI_K_BOOKMARK, c_bookmark, MG_EDIT },
    { TR_cmd_bookmarks, UI_K_BOOKMARKS, c_bookmarks, MG_GO },
    { TR_cmd_format, UI_K_FORMAT, c_format, MG_EDIT },
    { TR_cmd_copy_reference, UI_K_COPY_REFERENCE, c_copy_reference, MG_EDIT },
    { TR_cmd_light, UI_K_NONE, c_light, MG_VIEW },
    { TR_cmd_dark, UI_K_NONE, c_dark, MG_VIEW },
    { TR_cmd_system, UI_K_NONE, c_system, MG_VIEW },
    { TR_cmd_caret_off, UI_K_NONE, c_caret_off, MG_VIEW },
    { TR_cmd_caret_snappy, UI_K_NONE, c_caret_snappy, MG_VIEW },
    { TR_cmd_caret_gliding, UI_K_NONE, c_caret_gliding, MG_VIEW },
    { TR_cmd_settings, UI_K_SETTINGS, c_settings, MG_FILE },
    { TR_cmd_zoom_in, UI_K_ZOOM_IN, c_zoom_in, MG_VIEW },
    { TR_cmd_zoom_out, UI_K_ZOOM_OUT, c_zoom_out, MG_VIEW },
    { TR_cmd_zoom_reset, UI_K_ZOOM_RESET, c_zoom_reset, MG_VIEW },
    { TR_cmd_usage, UI_K_NONE, c_usage, MG_VIEW },
    { TR_cmd_whats_new, UI_K_NONE, c_whats_new, MG_NONE },   /* the palette only (no Help menu) */
    { TR_cmd_agents, UI_K_NONE, c_agents, MG_THREAD },
    { TR_cmd_server_connect, UI_K_NONE, c_server_connect, MG_FILE },
    { TR_cmd_server_files, UI_K_NONE, c_server_files, MG_FILE },
    { TR_cmd_servers, UI_K_NONE, c_servers, MG_FILE },
    { TR_cmd_env_switch, UI_K_NONE, c_env_switch, MG_FILE },
    { TR_cmd_env_connect, UI_K_NONE, c_env_connect, MG_FILE },
    { TR_cmd_md_bold, UI_K_MD_BOLD, c_md_bold, MG_MARKDOWN },
    { TR_cmd_md_italic, UI_K_MD_ITALIC, c_md_italic, MG_MARKDOWN },
    { TR_cmd_md_code, UI_K_MD_CODE, c_md_code, MG_MARKDOWN },
    { TR_cmd_md_strike, UI_K_MD_STRIKE, c_md_strike, MG_MARKDOWN },
    { TR_cmd_md_link, UI_K_MD_LINK, c_md_link, MG_MARKDOWN },
    { TR_cmd_md_image, UI_K_NONE, c_md_image, MG_MARKDOWN },
    { TR_cmd_md_plain, UI_K_NONE, c_md_plain, MG_MARKDOWN },
    { TR_cmd_md_h1, UI_K_NONE, c_md_h1, MG_MARKDOWN },
    { TR_cmd_md_h2, UI_K_NONE, c_md_h2, MG_MARKDOWN },
    { TR_cmd_md_h3, UI_K_NONE, c_md_h3, MG_MARKDOWN },
    { TR_cmd_md_h4, UI_K_NONE, c_md_h4, MG_MARKDOWN },
    { TR_cmd_md_h5, UI_K_NONE, c_md_h5, MG_MARKDOWN },
    { TR_cmd_md_h6, UI_K_NONE, c_md_h6, MG_MARKDOWN },
    { TR_cmd_md_quote, UI_K_NONE, c_md_quote, MG_MARKDOWN },
    { TR_cmd_md_bullet, UI_K_NONE, c_md_bullet, MG_MARKDOWN },
    { TR_cmd_md_ordered, UI_K_NONE, c_md_ordered, MG_MARKDOWN },
    { TR_cmd_md_task, UI_K_NONE, c_md_task, MG_MARKDOWN },
    { TR_cmd_md_code_block, UI_K_NONE, c_md_code_block, MG_MARKDOWN },
    { TR_cmd_md_table, UI_K_NONE, c_md_table, MG_MARKDOWN },
    { TR_cmd_md_rule, UI_K_NONE, c_md_rule, MG_MARKDOWN },
};
#define NCOMMANDS ((int)(sizeof commands / sizeof commands[0]))

static bool command_off(int i) {   /* 12-10: the bots' commands, with bots off; the remote desktop with none to show */
    if (commands[i].name == TR_cmd_desk) return !ui_desk_can_toggle();
    if (commands[i].name == TR_cmd_remote_files || commands[i].name == TR_cmd_remote_ports) return !ui_rtools_has();
    if (commands[i].group == MG_MARKDOWN) return !ui_md_can();
    return !ui_bots_on() && (commands[i].name == TR_cmd_new_bot || commands[i].name == TR_cmd_bot_automations);
}

bool ui_picker_test_offers(int name) {
    for (int i = 0; i < NCOMMANDS; i++) if (commands[i].name == name) return !command_off(i);
    return false;
}

/* ">...": the commands by a fuzzy match of their names; all of them in order with no name */
static void rank_commands(void) {
    char needle[256];
    size_t nq = yb_fuzzy_normalize(P.query + 1, needle, sizeof needle);
    long best[PICKER_ROWS];
    P.nhits = 0;
    for (int i = 0; i < NCOMMANDS; i++) {
        if (command_off(i)) continue;
        long s = nq ? yb_fuzzy_score(needle, nq, yc_tr(commands[i].name), NULL) : -i;
        if (nq && s < 0) continue;
        if (P.nhits == PICKER_ROWS && s <= best[PICKER_ROWS - 1]) continue;
        yb_topk_add(best, P.hits, &P.nhits, PICKER_ROWS, s, i);
    }
    if (P.sel >= P.nhits) P.sel = P.nhits ? P.nhits - 1 : 0;
}

/* L7: the commands as macOS menus (os/menubar.h), built again only when the language or a shortcut changed (a hash
 * of what they show; 47 short strings a frame). A pick runs its command on the next frame, here with the frame's ui. */
static int menu_pending = -1;
static void menu_picked(int id) { menu_pending = id - 1; yb_wake_ui(); }

void ui_menubar_frame(cui_ctx *ui) {
    if (menu_pending >= 0 && menu_pending < NCOMMANDS) { int i = menu_pending; menu_pending = -1; if (!command_off(i)) commands[i].run(ui); }
    static const int heads[MG_COUNT] = { 0, TR_menu_file, TR_menu_edit, TR_menu_view, TR_menu_go, TR_menu_thread };
    static unsigned was;
    static bool built;
    unsigned h = (2166136261u ^ (unsigned)yc_tr_locale()) * 16777619u ^ (unsigned)ui_bots_on();
    for (int i = 0; i < NCOMMANDS; i++) {
        const char *k = ui_keys(commands[i].keys);
        for (const char *c = k ? k : ""; *c; c++) h = (h ^ (unsigned char)*c) * 16777619u;
        h = (h ^ (unsigned)i) * 16777619u;
    }
    if (built && h == was) return;
    built = true;
    was = h;
    yb_menubar_item items[NCOMMANDS + MG_COUNT];
    int n = 0;
    for (int g = MG_FILE; g < MG_COUNT; g++) {
        items[n++] = (yb_menubar_item){ .label = yc_tr(heads[g]), .menu = true };
        for (int i = 0; i < NCOMMANDS; i++)
            if (commands[i].group == g && !command_off(i)) items[n++] = (yb_menubar_item){ .label = yc_tr(commands[i].name), .keys = ui_keys(commands[i].keys), .id = i + 1 };
    }
    yb_menubar_set(items, n, menu_picked);
}

typedef struct { char name[96], keys[32]; bool selected, hovered; } command_paint;

static void paint_command_row(cui_ctx *ui, cui_rect r, void *user) {
    const command_paint *c = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, c->selected, true, c->hovered);   /* selected: the row the keys are on (the picker has them) */
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 8, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), c->name, -1);
    if (c->keys[0]) {   /* Winc's keycap: 20 high, the keys small and muted */
        float kw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, c->keys, -1).width;
        cui_rect chip = { r.x + r.w - 6 - kw - 14, (float)(int)(r.y + (r.h - 20) / 2 + 0.5f), kw + 14, 20 };
        cui_draw_rect(ui, chip, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->selected_inactive));
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ chip.x + 7, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, chip.y, chip.h) },
                      kit_c(p->text_muted), c->keys, -1);
    }
}

void ui_palette_open(cui_ctx *ui) {
    ui_picker_open(ui);
    yb_snprintf(P.query, sizeof P.query, ">");
    P.sel = 0;
}

void ui_picker_open(cui_ctx *ui) {
    if (P.open) { P.focus = true; return; }
    memset(&P, 0, sizeof P);   /* a fade-out still going stops: the card opens anew */
    P.open = P.focus = true;
    P.last_ver = (uint64_t)-1;
    P.in = kit_clock_start(ui, DIALOG_IN);
}

bool ui_picker_shown(void) { return P.open; }

void ui_picker_open_query(cui_ctx *ui, const char *q) {
    ui_picker_open(ui);
    yb_snprintf(P.query, sizeof P.query, "%s", q);
    P.sel = 0;
}

/* "*...": the open file's bookmarks, by a fuzzy match of their lines' text; in line order with none */
static void rank_bookmarks(void) {
    const size_t *lines;
    int n = kit_editor_bookmarks(&lines);
    char needle[256];
    size_t nq = yb_fuzzy_normalize(P.query + 1, needle, sizeof needle);
    long best[PICKER_ROWS];
    P.nhits = 0;
    for (int i = 0; i < n; i++) {
        if (!nq) { if (P.nhits == PICKER_ROWS) break; P.hits[P.nhits++] = i; continue; }
        char text[200];
        kit_editor_line_text(lines[i], text, sizeof text);
        long sc = yb_fuzzy_score(needle, nq, text, NULL);
        if (sc < 0 || (P.nhits == PICKER_ROWS && sc <= best[PICKER_ROWS - 1])) continue;
        yb_topk_add(best, P.hits, &P.nhits, PICKER_ROWS, sc, i);
    }
    if (P.sel >= P.nhits) P.sel = P.nhits ? P.nhits - 1 : 0;
}

/* "!...": the open file's problems (lint step 2), errors and warnings first, by a fuzzy match of what they say */
static void rank_problems(void) {
    const yb_problem *pr;
    int n = kit_editor_problems(&pr);
    char needle[256];
    size_t nq = yb_fuzzy_normalize(P.query + 1, needle, sizeof needle);
    P.nhits = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n && P.nhits < PICKER_ROWS; i++) {
            if ((pass == 0) != (pr[i].level <= YB_PROB_WARNING)) continue;
            if (nq && yb_fuzzy_score(needle, nq, kit_editor_problem_text(&pr[i]), NULL) < 0) continue;
            P.hits[P.nhits++] = i;
        }
    if (P.sel >= P.nhits) P.sel = P.nhits ? P.nhits - 1 : 0;
}

/* "@...": the open file's symbols, by a fuzzy match of their names; in file order with no name */
static void rank_symbols(void) {
    int n = 0;
    const yb_symbol *s = kit_editor_symbols(&n);
    char needle[256];
    size_t nq = yb_fuzzy_normalize(P.query + 1, needle, sizeof needle);
    long best[PICKER_ROWS];
    P.nhits = 0;
    for (int i = 0; i < n; i++) {
        if (!nq) { if (P.nhits == PICKER_ROWS) break; P.hits[P.nhits++] = i; continue; }
        long sc = yb_fuzzy_score(needle, nq, s[i].name, NULL);
        if (sc < 0 || (P.nhits == PICKER_ROWS && sc <= best[PICKER_ROWS - 1])) continue;
        yb_topk_add(best, P.hits, &P.nhits, PICKER_ROWS, sc, i);
    }
    if (P.sel >= P.nhits) P.sel = P.nhits ? P.nhits - 1 : 0;
}

/* "#...": the projects by a fuzzy match of their names, the last used first among equals; with no name in that order, the
 * one shown last. query: the letters after the "#", or a plain query's (cap of them, then) */
static void rank_projects(const char *query, int cap) {
    static int64_t order[UI_RECENT_PROJECTS * 2];   /* (past them left out: the thread list has them) */
    const ui_project *cur = model_current_project();
    int n = ui_recent_projects(order, UI_RECENT_PROJECTS), recent = n, k = 0;
    for (int i = 0; i < M.nprojects && n < UI_RECENT_PROJECTS * 2; i++) {
        bool in = M.projects[i].bot != 0;
        for (int j = 0; j < recent && !in; j++) in = order[j] == M.projects[i].id;
        if (!in) order[n++] = M.projects[i].id;
    }
    for (int i = 0; cur && i < n; i++) if (order[i] == cur->id) { memmove(&order[i], &order[i + 1], sizeof order[0] * (size_t)(n - i - 1)); order[n - 1] = cur->id; break; }
    char needle[256];
    size_t nq = yb_fuzzy_normalize(query, needle, sizeof needle);
    long best[PICKER_ROWS];
    int at[PICKER_ROWS];
    for (int i = 0; i < n; i++) {
        const ui_project *p = model_project(order[i]);
        if (!p || p->bot || !p->name) continue;
        long sc = nq ? yb_fuzzy_score(needle, nq, p->name, NULL) : -i;
        if (nq && p->label && *p->label) { long l = yb_fuzzy_score(needle, nq, p->label, NULL); if (l > sc) sc = l; }   /* (its tile's name) */
        if ((nq && sc < 0) || (k == cap && sc <= best[cap - 1])) continue;
        yb_topk_add(best, at, &k, cap, sc, i);
    }
    P.nproj = k;
    for (int i = 0; i < k; i++) P.proj[i] = order[at[i]];
}

typedef struct { char name[160], path[512], right[YCS_NAME_CAP]; kit_tile tile; bool selected, hovered; } project_paint;

static void paint_project_row(cui_ctx *ui, cui_rect r, void *user) {
    const project_paint *w = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, w->selected, true, w->hovered);
    float cy = r.y + r.h / 2, x = r.x - 6 + PICKER_ICON_X, tys = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h);
    kit_tile_paint(ui, &w->tile, (cui_rect){ x, roundf(cy - 8), 16, 16 });   /* its tile, as every list of projects has it (views/projpick.c) */
    x = r.x - 6 + PICKER_TEXT_X;
    float right = r.x + r.w - 8;
    if (w->right[0]) {   /* its space */
        float rw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, w->right, -1).width;
        if (rw < (right - x) / 3) {
            cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - rw, tys }, kit_c(p->text_muted), w->right, -1);
            right -= rw + 12;
        }
    }
    char fit[512];
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, w->name, right - x, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), fit, -1);
    x += cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, fit, -1).width + 8;
    if (right - x > 20) {
        kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, w->path, right - x, true, fit, sizeof fit);
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, tys }, kit_c(p->text_dim), fit, -1);
    }
}

static bool project_row(cui_ctx *ui, int i, int row) {   /* P.proj[i], at that place among the rows */
    const ui_project *pr = model_project(P.proj[i]);
    if (!pr) return false;
    project_paint w;
    memset(&w, 0, sizeof w);
    yb_snprintf(w.name, sizeof w.name, "%s", pr->name ? pr->name : "");
    ui_home_path(pr->path, w.path, sizeof w.path);
    const ui_space *s = ui_space_get(ui_space_of(pr));
    if (s) yb_snprintf(w.right, sizeof w.right, "%s", s->name);
    dock_plain_tile(ui, pr, &w.tile, kit_c(kit_pal()->popup_bg));
    w.selected = row == P.sel;
    char id[24];
    yb_snprintf(id, sizeof id, "pproj-%d", i);
    w.hovered = kit_hovering(ui, id);
    return kit_painted(ui, id, CUI_FILL, CUI_PX(PICKER_ROW), paint_project_row, &w, sizeof w).clicked && P.open;
}

typedef struct {
    char name[200], kind[24];
    int sym;
    bool selected, hovered;
} symbol_paint;

static void paint_symbol_row(cui_ctx *ui, cui_rect r, void *user) {
    const symbol_paint *w = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, w->selected, true, w->hovered);
    float cy = r.y + r.h / 2;
    kit_color c = w->sym == YB_SYM_FUNCTION || w->sym == YB_SYM_METHOD ? p->syntax[KIT_SC_FUNCTION]
               : w->sym == YB_SYM_TYPE ? p->syntax[KIT_SC_BUILTIN] : w->sym == YB_SYM_MODULE ? p->syntax[KIT_SC_KEYWORD]
               : w->sym == YB_SYM_VARIABLE ? p->syntax[KIT_SC_PROPERTY] : p->text_muted;
    ui_icon_symbol(ui, r.x + 8, cy - 7.5f, w->sym, kit_c(c));
    float x = r.x + 8 + 12 + 8;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), w->name, -1);
    cui_text_metrics k = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, w->kind, -1);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + r.w - 8 - k.width, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) },
                  kit_c(p->text_dim), w->kind, -1);
}

/* the folder's files (RK_FILEINDEX), used this frame while the picker lists files: NULL until in */
static const ui_paths *IX;   /* this frame's only: the next version frees it */
static uint64_t IX_ver;
static int index_n(void) { return IX ? IX->nfiles : 0; }   /* quick open opens files: the folders after them left out */

/* U9: an index past RANK_SLICE_FROM files is scored a slice a frame (RANK_SLICE_S of the UI thread's time), the best
 * so far shown meanwhile; a new query starts again from its first file. whole: all at once (Return, the self test) */
#define RANK_SLICE_FROM 20000
#define RANK_SLICE_S 0.001
static bool rank(bool whole) {
    bool fresh = strcmp(P.last, P.query) || P.last_ver != IX_ver;
    if (!fresh && P.scan_at < 0) return true;
    if (fresh) {
        yb_snprintf(P.last, sizeof P.last, "%s", P.query);
        P.last_ver = IX_ver;
        P.nq = yb_fuzzy_normalize(P.query, P.needle, sizeof P.needle);
        P.nhits = 0;
        P.recent = 0;
        P.scan_at = 0;
    }
    const char *needle = P.needle;
    size_t nq = P.nq;
    long *best = P.best;
    if (!nq) P.scan_at = 0;
    if (!nq)   /* no query: the files opened last first, then the index's order */
        for (int r = 0; r < nrecent && P.nhits < PICKER_ROWS; r++)
            for (int i = 0; i < index_n(); i++)
                if (!strcmp(IX->p[i], recent_files[r])) { P.hits[P.nhits++] = i; P.recent++; break; }
    double until = yb_now() + RANK_SLICE_S;
    bool sliced = !whole && index_n() > RANK_SLICE_FROM;
    int i = nq ? P.scan_at : 0;
    for (; i < index_n(); i++) {
        if (!nq) {
            if (P.nhits == PICKER_ROWS) break;
            bool dup = false;
            for (int k = 0; k < P.recent; k++) dup |= P.hits[k] == i;
            if (!dup) P.hits[P.nhits++] = i;
            continue;
        }
        if (sliced && (i & 255) == 0 && i > P.scan_at && yb_now() > until) break;   /* the rest next frame */
        long s = yb_fuzzy_score(needle, nq, IX->p[i], NULL);
        if (s >= 0) yb_topk_add(best, P.hits, &P.nhits, PICKER_ROWS, s, i);
    }
    P.scan_at = nq && i < index_n() ? i : -1;
    int rows = P.nhits + P.nproj;
    if (P.sel >= rows) P.sel = rows ? rows - 1 : 0;
    return P.scan_at < 0;
}

/* a row's band (Winc's draw_pick_row): the chosen one in the neutral selection, a hovered one lighter */
static void pick_band(cui_ctx *ui, cui_rect r, bool selected, bool hovered) {
    kit_item_band(ui, r, selected, true, hovered);
}

typedef struct {
    char name[256], dir[512];
    unsigned char marked[256];   /* the name's bytes the query matched (1), drawn in the accent */
    bool selected, hovered, recent_tag, folder, soft;   /* soft: the @ list's, picked without the focused accent */
} row_paint;

static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    const row_paint *w = user;
    const kit_palette *p = kit_pal();
    if (w->soft) kit_item_band(ui, r, w->selected, false, w->hovered);
    else pick_band(ui, r, w->selected, w->hovered);
    float cy = r.y + r.h / 2, x = r.x - 6 + PICKER_ICON_X, ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h);
    if (w->folder) ui_icon_folder(ui, x, roundf(cy - 6), false, kit_c(p->folder));   /* a folder (the @ list's), as the file tree draws it */
    else ui_icon_file(ui, x, cy, w->name, p->dark);
    x = r.x - 6 + PICKER_TEXT_X;
    /* the name in runs: the letters the query matched in the accent, the rest in the text color */
    for (int i = 0; w->name[i];) {
        int n = 0;
        bool mark = w->marked[i];
        while (w->name[i + n] && (bool)w->marked[i + n] == mark) {
            n++;
            while (w->name[i + n] && ((unsigned char)w->name[i + n] & 0xC0) == 0x80) n++;   /* a whole character */
        }
        float at = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, w->name, i).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x + at, ty }, kit_c(mark ? p->accent : p->text), w->name + i, n);
        i += n;
    }
    x += cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, w->name, -1).width + 8;
    float right = r.x + r.w - 6;
    if (w->recent_tag) {   /* the "recently opened" group's first row, at its right */
        const char *tag = TR(picker_recent);
        float tw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, tag, -1).width;
        right -= tw;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), tag, -1);
        right -= 12;
    }
    if (w->dir[0] && right - x > 20) {
        char dir[512];
        kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, w->dir, right - x, true, dir, sizeof dir);
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), dir, -1);
    }
}

/* the bar: a magnifier on the files' icon line, the query, the count at the right (Winc's draw_picker) */
typedef struct { char count[64]; } bar_paint;
static void paint_bar(cui_ctx *ui, cui_rect r, void *user) {
    const bar_paint *b = user;
    const kit_palette *p = kit_pal();
    float cy = r.y + r.h / 2, x = r.x + PICKER_ICON_X + 6;
    kit_stroke s[2] = { { KIT_STROKE_CIRCLE, { x - 1.5f, cy - 1.5f, 4.75f, 0, 0 } },
                       { KIT_STROKE_LINE, { x - 1.5f + 4.1f, cy - 1.5f + 4.1f, x + 6, cy + 6, 0 } } };
    kit_stroke_draw(ui, s, 2, 1.5f, kit_c(p->text_dim));
    float cw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, b->count, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + r.w - 14 - cw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), b->count, -1);
    cui_draw_rect(ui, (cui_rect){ r.x + 1, r.y + r.h - 1, r.w - 2, 1 }, CUI_CORNERS(0), kit_c(p->border));
}

static cui_ctx *choose_ui;

static void choose(int64_t root, int i) {
    if (P.query[0] == '>') {   /* a command: the card closes first, so one that opens it again keeps it */
        picker_close(choose_ui);
        if (i >= 0 && i < P.nhits && choose_ui) commands[P.hits[i]].run(choose_ui);
        return;
    }
    if (P.query[0] == '#') {   /* to a project, as its tile goes */
        picker_close(choose_ui);
        if (i >= 0 && i < P.nproj) ui_dock_open(P.proj[i]);
        return;
    }
    if (P.query[0] == ':') {   /* go to a line of the open file */
        int line = atoi(P.query + 1);
        if (line > 0) M.files.goto_line = line;
    } else if (P.query[0] == '@') {   /* to a symbol: its name selected */
        int n = 0;
        const yb_symbol *s = kit_editor_symbols(&n);
        if (i >= 0 && i < P.nhits && P.hits[i] < n) {
            const yb_symbol *y = &s[P.hits[i]];
            M.files.goto_line = y->line + 1;
            M.files.goto_at = y->col;
            M.files.goto_len = (int)strlen(y->name);
            kit_editor_focus_next();
        }
    } else if (P.query[0] == '!') {   /* to a problem */
        const yb_problem *pr;
        int n = kit_editor_problems(&pr);
        if (i >= 0 && i < P.nhits && P.hits[i] < n) {
            M.files.goto_line = (int)pr[P.hits[i]].line + 1;
            M.files.goto_at = (int)pr[P.hits[i]].col;
            M.files.goto_len = (int)pr[P.hits[i]].len;
            kit_editor_focus_next();
        }
    } else if (P.query[0] == '*') {   /* to a bookmark's line */
        const size_t *lines;
        int n = kit_editor_bookmarks(&lines);
        if (i >= 0 && i < P.nhits && P.hits[i] < n) { M.files.goto_line = (int)lines[P.hits[i]] + 1; kit_editor_focus_next(); }
    } else if (i >= P.nhits && i < P.nhits + P.nproj) ui_dock_open(P.proj[i - P.nhits]);   /* a project after the files */
    else if (i >= 0 && i < P.nhits && P.hits[i] < index_n()) ui_tab_open_file(root, IX->p[P.hits[i]], false);
    picker_close(choose_ui);
}

typedef struct {
    char name[256], where[64], text[200];
    bool selected, hovered, here;
} nav_paint;

static void paint_nav_row(cui_ctx *ui, cui_rect r, void *user) {
    const nav_paint *w = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, w->selected, true, w->hovered);
    float cy = r.y + r.h / 2, ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h), tys = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h);
    ui_icon_file(ui, r.x + 8, cy, w->name, p->dark);
    float x = r.x + 8 + 12 + 8;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, ty }, kit_c(p->text), w->name, -1);
    x += cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, w->name, -1).width + 6;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, tys }, kit_c(p->text_dim), w->where, -1);
    x += cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, w->where, -1).width + 12;
    cui_push_clip(ui, (cui_rect){ x, r.y, r.x + r.w - 8 - x, r.h });
    cui_draw_text(ui, CUI_FONT_MONO, KIT_FONT_SMALL, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_MONO, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_muted), w->text, -1);
    cui_pop_clip(ui);
}

/* go to definition and usages: the card listing their results (nav.c) */
/* A press outside the card (its rectangle as laid out last frame), or the window losing the
 * keyboard: the card goes, as a popover does. It is a card in the page, not a CUI popover, so
 * nothing closed it before (a click in the editor took the keyboard and left it open). The press
 * still reaches what it was on. */
static bool pressed_away(cui_ctx *ui, const char *card, bool *was_focused) {
    bool focused = cui_window_focused(ui), blurred = *was_focused && !focused;
    *was_focused = focused;
    if (blurred) return true;
    if (!cui_mouse_clicked(ui, CUI_MOUSE_LEFT) && !cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) return false;
    cui_rect r = cui_get_rect(ui, cui_make_id(ui, card));
    cui_vec2 m = cui_mouse_pos(ui);
    return r.w > 0 && !(m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h);
}

static void nav_card(cui_ctx *ui, float width) {
    static int sel;
    static bool was_open;
    if (!was_open) sel = 0;
    was_open = true;
    ui_nav_frame();
    if (!ui_nav_shown()) { was_open = false; return; }
    int n = ui_nav_count();
    static bool nav_focused;
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE) || pressed_away(ui, "nav-card", &nav_focused)) { ui_nav_close(); was_open = false; return; }
    if (cui_key_pressed(ui, CUI_KEY_DOWN) && n) sel = (sel + 1) % n;
    if (cui_key_pressed(ui, CUI_KEY_UP) && n) sel = (sel + n - 1) % n;
    if (cui_key_pressed(ui, CUI_KEY_ENTER) && n) { ui_nav_choose(sel < n ? sel : 0); was_open = false; return; }
    if (sel >= n) sel = n ? n - 1 : 0;
    const kit_palette *p = kit_pal();
    float w = width - 48 < PICKER_W ? width - 48 : PICKER_W;
    int chosen = -1;
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_top = 8) {
        cui_column(ui, .id = "nav-card", .width = CUI_PX(w), .bg = kit_c(p->popup_bg), .border = 1, .border_color = kit_c(p->popup_border),
                   .radius = KIT_RADIUS_POPUP, .elevation = CUI_ELEVATION_FLOATING, .pad = PICKER_PAD) {
            char head[260];
            yb_snprintf(head, sizeof head, "%s%s", ui_nav_title(), ui_nav_running() ? "  …" : "");
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(PICKER_ROW + 4), .pad_x = 8, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, head, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
            }
            cui_scroll(ui, .id = "nav-list", .width = CUI_FILL, .height = CUI_PX((n < PICKER_ROWS ? (n ? n : 1) : PICKER_ROWS) * PICKER_ROW)) {
                for (int i = 0; i < n; i++) {
                    ui_nav_hit h;
                    if (!ui_nav_hit_at(i, &h)) break;
                    nav_paint np;
                    memset(&np, 0, sizeof np);
                    const char *slash = strrchr(h.path, '/');
                    yb_snprintf(np.name, sizeof np.name, "%s", slash ? slash + 1 : h.path);
                    if (h.here) TRF(np.where, sizeof np.where, picker_nav_here, TN("line", h.line));
                    else TRF(np.where, sizeof np.where, picker_nav_line, TN("line", h.line));
                    yb_snprintf(np.text, sizeof np.text, "%s", h.text ? h.text : "");
                    np.selected = i == sel;
                    char id[24];
                    yb_snprintf(id, sizeof id, "nav-%d", i);
                    np.hovered = kit_hovering(ui, id);
                    cui_canvas_result r = kit_painted(ui, id, CUI_FILL, CUI_PX(PICKER_ROW), paint_nav_row, &np, sizeof np);
                    if (r.hovered && !h.here) kit_tooltip(ui, h.path, UI_K_NONE);
                    if (r.clicked) chosen = i;
                }
                if (!n) {
                    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(PICKER_ROW), .pad_x = 8) {
                        kit_text(ui, ui_nav_running() ? TR(picker_looking) : TR(picker_nothing), .tone = KIT_TONE_DIM, .nowrap = true);
                    }
                }
            }
        }
    }
    if (chosen >= 0) { ui_nav_choose(chosen); was_open = false; }
}

/* the card, in the main card's top layer; width: the main card's */
/* the code points of path the query matched, as bytes of its name (the part after the last slash) */
static void mark_name_q(const char *query, const char *path, const char *name, unsigned char *marked, size_t cap) {
    memset(marked, 0, cap);
    char needle[256];
    size_t nq = yb_fuzzy_normalize(query, needle, sizeof needle);
    if (!nq) return;
    size_t at[256];
    if (yb_fuzzy_score(needle, nq, path, at) < 0) return;
    size_t chars = 0, name_from = 0;   /* code points before the name */
    for (const char *c = path; c < name; c++) if (((unsigned char)*c & 0xC0) != 0x80) chars++;
    name_from = chars;
    size_t count = 0;
    for (const char *c = needle; *c; c++) if (((unsigned char)*c & 0xC0) != 0x80) count++;
    for (size_t k = 0; k < count && k < 256; k++) {
        if (at[k] < name_from) continue;
        size_t want = at[k] - name_from, cp = 0;
        for (size_t b = 0; name[b] && b < cap; b++) {
            if (((unsigned char)name[b] & 0xC0) == 0x80) continue;
            if (cp++ == want) { marked[b] = 1; break; }
        }
    }
}
static void mark_name(const char *path, const char *name, unsigned char *marked, size_t cap) { mark_name_q(P.query, path, name, marked, cap); }

/* quick open's row for a file elsewhere (the composer's @ list): its kind's icon, the name with the letters the
 * query matched in the accent, its folder dimmed; true when clicked */
bool ui_file_row(cui_ctx *ui, const char *path, const char *query, bool selected) {
    row_paint w;
    memset(&w, 0, sizeof w);
    char bare[512];   /* a folder's path without its "/" */
    size_t pn = strlen(path);
    w.folder = pn > 1 && path[pn - 1] == '/';
    yb_snprintf(bare, sizeof bare, "%.*s", (int)(w.folder ? pn - 1 : pn), path);
    const char *name = strrchr(bare, '/');
    name = name ? name + 1 : bare;
    yb_snprintf(w.name, sizeof w.name, "%s", name);
    if (name > bare) yb_snprintf(w.dir, sizeof w.dir, "%.*s", (int)(name - bare - 1), bare);
    mark_name_q(query ? query : "", bare, name, w.marked, sizeof w.marked);
    w.selected = selected;
    w.soft = true;
    w.hovered = kit_hovering(ui, "file-row");
    cui_canvas_result r = kit_painted(ui, "file-row", CUI_FILL, CUI_PX(PICKER_ROW), paint_row, &w, sizeof w);
    if (w.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return r.clicked;
}

void ui_picker(cui_ctx *ui, float width) {
    IX = NULL;   /* set below while it lists files */
    if (ui_nav_shown()) { P.open = false; nav_card(ui, width); return; }
    bool closing = !P.open && P.out.duration > 0 && !kit_clock_done(ui, P.out);
    if (!P.open && !closing) return;
    choose_ui = ui;
    bool command_mode = P.query[0] == '>', project_mode = P.query[0] == '#';
    int64_t root = model_view_root();   /* the folder's files: the selected thread's, else the project's */
    if (!root && !command_mode && !project_mode) { P.open = false; return; }
    bool line_mode = P.query[0] == ':', symbol_mode = P.query[0] == '@', mark_mode = P.query[0] == '*', problem_mode = P.query[0] == '!';
    bool file_mode = !command_mode && !line_mode && !symbol_mode && !mark_mode && !problem_mode && !project_mode;
    IX = file_mode ? model_file_index(root, YC_PRIO_VISIBLE, &IX_ver) : NULL;   /* only while it lists files */
    if (!IX) IX_ver = 0;
    if (P.open) {   /* (Escape below may close it this frame) */
        P.nproj = 0;
        if (command_mode) rank_commands();
        else if (symbol_mode) rank_symbols();
        else if (mark_mode) rank_bookmarks();
        else if (problem_mode) rank_problems();
        else if (project_mode) { P.nhits = 0; rank_projects(P.query + 1, PICKER_ROWS); if (P.sel >= P.nproj) P.sel = P.nproj ? P.nproj - 1 : 0; }
        else if (!line_mode) { if (P.query[0]) rank_projects(P.query, PICKER_PROJECTS); if (!rank(false)) cui_request_wakeup(ui, 0); }   /* U9: more of the index next frame */
        else P.nhits = 0;
        /* Escape: it fades out from this frame on; returning here left one frame with no card at all
         * before the fade began, a blink */
        static bool picker_focused;
        if (cui_key_pressed(ui, CUI_KEY_ESCAPE) || pressed_away(ui, "picker-card", &picker_focused)) { picker_close(ui); closing = true; }
        int rows = P.nhits + P.nproj;
        if (cui_key_pressed(ui, CUI_KEY_DOWN) && rows) P.sel = (P.sel + 1) % rows;
        if (cui_key_pressed(ui, CUI_KEY_UP) && rows) P.sel = (P.sel + rows - 1) % rows;
    }
    const kit_palette *p = kit_pal();
    float w = width - 48 < PICKER_W ? width - 48 : PICKER_W;
    /* Winc's dialog_curve: in, from 95% and transparent; out, to 98% and transparent */
    float opacity, scale;
    if (P.open) { float k = kit_clock_progress(ui, P.in); opacity = k; scale = 0.95f + 0.05f * k; }
    else { float k = kit_clock_progress(ui, P.out); opacity = 1 - k; scale = 1 - 0.02f * k; }
    last_opacity = opacity;
    last_scale = scale;
    drawn_frames++;
    bar_paint bp;
    memset(&bp, 0, sizeof bp);
    if (command_mode) TRF(bp.count, sizeof bp.count, picker_commands, TN("n", P.nhits));
    else if (symbol_mode) TRF(bp.count, sizeof bp.count, picker_symbols, TN("n", P.nhits));
    else if (mark_mode) TRF(bp.count, sizeof bp.count, picker_bookmarks, TN("n", P.nhits));
    else if (problem_mode) TRF(bp.count, sizeof bp.count, picker_problems, TN("n", P.nhits));
    else if (project_mode) TRF(bp.count, sizeof bp.count, picker_projects, TN("n", P.nproj));
    else if (!line_mode && P.query[0]) {
        char shown[24];
        yb_snprintf(shown, sizeof shown, "%d%s", P.nhits, P.nhits == PICKER_ROWS ? "+" : "");
        TRF(bp.count, sizeof bp.count, picker_files_of, TS("shown", shown), TN("n", index_n()));
    }
    else if (!line_mode) TRF(bp.count, sizeof bp.count, picker_files, TN("n", index_n()));
    float count_w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, bp.count, -1).width;
    int chosen = -1;   /* Enter or a click: acted on once the card is built (not while it fades out) */
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_top = 8) {
        cui_column(ui, .id = "picker-card", .width = CUI_PX(w), .bg = kit_c(p->popup_bg), .border = 1, .border_color = kit_c(p->popup_border),
                   .radius = KIT_RADIUS_POPUP, .elevation = CUI_ELEVATION_FLOATING, .opacity = opacity < 0.02f ? 0.02f : opacity, .scale = scale, .clip = true) {
            int r = 0;
            cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(KIT_BAR_HEIGHT)) {
                cui_canvas(ui, "picker-bar", CUI_FILL, CUI_FILL, paint_bar, &bp, sizeof bp);
                cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_left = PICKER_TEXT_X, .pad_right = 14 + count_w + 12) {
                    if (closing)   /* fading out: the query as text, so nothing dims at once and nothing keeps the keyboard */
                        kit_text(ui, P.query[0] ? P.query : TR(picker_placeholder), .nowrap = true, .tone = P.query[0] ? KIT_TONE_TEXT : KIT_TONE_DIM);
                    else {
                        r = kit_input(ui, "picker-query", P.query, sizeof P.query, .placeholder = TR(picker_placeholder), .autofocus = P.focus, .height = 24);
                        P.has_keys = cui_focused_id(ui) == cui_last_id(ui);
                    }
                }
            }
            P.focus = false;
            if (closing) r = 0;
            if (r & CUI_CHANGED) P.sel = 0;
            if (r & CUI_SUBMITTED) chosen = P.sel;
            cui_column(ui, .width = CUI_FILL, .pad = PICKER_PAD) {
                if (line_mode) {
                    char hint[64];
                    TRF(hint, sizeof hint, picker_go_to_line, TN("line", atoi(P.query + 1)));
                    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(PICKER_ROW), .pad_left = PICKER_TEXT_X - 6, .align = CUI_ALIGN_CENTER) {
                        kit_text(ui, hint, .tone = KIT_TONE_MUTED, .nowrap = true);
                    }
                }
                if (symbol_mode) {
                    int ns = 0;
                    const yb_symbol *syms = kit_editor_symbols(&ns);
                    for (int i = 0; i < P.nhits && P.hits[i] < ns; i++) {
                        const yb_symbol *y = &syms[P.hits[i]];
                        symbol_paint sp;
                        memset(&sp, 0, sizeof sp);
                        yb_snprintf(sp.name, sizeof sp.name, "%s", y->name);
                        yb_snprintf(sp.kind, sizeof sp.kind, "%s", yb_symbol_kind_name(y->kind));
                        sp.sym = y->kind;
                        sp.selected = i == P.sel;
                        char id[24];
                        yb_snprintf(id, sizeof id, "psym-%d", i);
                        sp.hovered = kit_hovering(ui, id);
                        if (kit_painted(ui, id, CUI_FILL, CUI_PX(PICKER_ROW), paint_symbol_row, &sp, sizeof sp).clicked && P.open) chosen = i;
                    }
                    if (!P.nhits)
                        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(PICKER_ROW), .pad_left = PICKER_TEXT_X - 6, .align = CUI_ALIGN_CENTER) {
                            kit_text(ui, ns ? TR(picker_no_symbol) : TR(picker_no_symbols), .tone = KIT_TONE_DIM, .nowrap = true);
                        }
                }
                if (problem_mode) {   /* a problem: what it says, its line at the right */
                    const yb_problem *pr;
                    int np = kit_editor_problems(&pr);
                    for (int i = 0; i < P.nhits && P.hits[i] < np; i++) {
                        command_paint cp;
                        memset(&cp, 0, sizeof cp);
                        yb_snprintf(cp.name, sizeof cp.name, "%s", kit_editor_problem_text(&pr[P.hits[i]]));
                        TRF(cp.keys, sizeof cp.keys, picker_line, TN("line", pr[P.hits[i]].line + 1));
                        cp.selected = i == P.sel;
                        char id[24];
                        yb_snprintf(id, sizeof id, "pprob-%d", i);
                        cp.hovered = kit_hovering(ui, id);
                        if (kit_painted(ui, id, CUI_FILL, CUI_PX(PICKER_ROW), paint_command_row, &cp, sizeof cp).clicked && P.open) chosen = i;
                    }
                    if (!P.nhits)
                        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(PICKER_ROW), .pad_left = 8, .align = CUI_ALIGN_CENTER) {
                            kit_text(ui, TR(picker_no_problems), .tone = KIT_TONE_DIM, .nowrap = true);
                        }
                }
                if (mark_mode) {   /* a bookmark: its line's text, the line number at the right */
                    const size_t *lines;
                    int nm = kit_editor_bookmarks(&lines);
                    for (int i = 0; i < P.nhits && P.hits[i] < nm; i++) {
                        command_paint cp;
                        memset(&cp, 0, sizeof cp);
                        kit_editor_line_text(lines[P.hits[i]], cp.name, sizeof cp.name);
                        if (!cp.name[0]) yb_snprintf(cp.name, sizeof cp.name, "%s", TR(picker_empty_line));
                        TRF(cp.keys, sizeof cp.keys, picker_line, TN("line", lines[P.hits[i]] + 1));
                        cp.selected = i == P.sel;
                        char id[24];
                        yb_snprintf(id, sizeof id, "pmark-%d", i);
                        cp.hovered = kit_hovering(ui, id);
                        if (kit_painted(ui, id, CUI_FILL, CUI_PX(PICKER_ROW), paint_command_row, &cp, sizeof cp).clicked && P.open) chosen = i;
                    }
                    if (!P.nhits)
                        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(PICKER_ROW), .pad_left = 8, .align = CUI_ALIGN_CENTER) {
                            char none[96];
                            if (nm) yb_snprintf(none, sizeof none, "%s", TR(picker_no_bookmark));
                            else TRF(none, sizeof none, picker_no_bookmarks, TS("keys", ui_keys(UI_K_BOOKMARK)));
                            kit_text(ui, none, .tone = KIT_TONE_DIM, .nowrap = true);
                        }
                }
                for (int i = 0; i < P.nhits && command_mode; i++) {
                    command_paint cp;
                    memset(&cp, 0, sizeof cp);
                    yb_snprintf(cp.name, sizeof cp.name, "%s", yc_tr(commands[P.hits[i]].name));
                    yb_snprintf(cp.keys, sizeof cp.keys, "%s", ui_keys(commands[P.hits[i]].keys) ? ui_keys(commands[P.hits[i]].keys) : "");
                    cp.selected = i == P.sel;
                    char id[24];
                    yb_snprintf(id, sizeof id, "pcmd-%d", i);
                    cp.hovered = kit_hovering(ui, id);
                    if (kit_painted(ui, id, CUI_FILL, CUI_PX(PICKER_ROW), paint_command_row, &cp, sizeof cp).clicked && P.open) chosen = i;
                }
                if (command_mode && !P.nhits)
                    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(PICKER_ROW), .pad_left = 8, .align = CUI_ALIGN_CENTER) {
                        kit_text(ui, TR(picker_no_command), .tone = KIT_TONE_DIM, .nowrap = true);
                    }
                for (int i = 0; i < P.nhits && file_mode && P.hits[i] < index_n(); i++) {
                    const char *path = IX->p[P.hits[i]];
                    const char *slash = strrchr(path, '/');
                    row_paint rp;
                    memset(&rp, 0, sizeof rp);
                    yb_snprintf(rp.name, sizeof rp.name, "%s", slash ? slash + 1 : path);
                    if (slash) yb_snprintf(rp.dir, sizeof rp.dir, "%.*s", (int)(slash - path), path);
                    mark_name(path, slash ? slash + 1 : path, rp.marked, sizeof rp.marked);
                    rp.selected = i == P.sel;
                    rp.recent_tag = i == 0 && P.recent > 0 && !P.query[0];
                    char id[24];
                    yb_snprintf(id, sizeof id, "pick-%d", i);
                    rp.hovered = kit_hovering(ui, id);
                    if (kit_painted(ui, id, CUI_FILL, CUI_PX(PICKER_ROW), paint_row, &rp, sizeof rp).clicked && P.open) chosen = i;
                }
                for (int i = 0; i < P.nproj && project_mode; i++) if (project_row(ui, i, i)) chosen = i;
                if (project_mode && !P.nproj)
                    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(PICKER_ROW), .pad_left = 8, .align = CUI_ALIGN_CENTER) {
                        kit_text(ui, TR(picker_no_project), .tone = KIT_TONE_DIM, .nowrap = true);
                    }
                static double list_since;   /* the file index on its way: placeholder rows, at once */
                if (file_mode && !IX) {
                    if (!list_since) list_since = cui_time(ui);
                    kit_skeleton(ui, "pick-wait", 6, PICKER_ROW, PICKER_TEXT_X, KIT_AT_ONCE(list_since));
                } else {
                    list_since = 0;
                    if (file_mode && !P.nhits && !P.nproj)
                        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(PICKER_ROW), .pad_left = PICKER_TEXT_X - 6, .align = CUI_ALIGN_CENTER) {
                            kit_text(ui, TR(picker_no_file), .tone = KIT_TONE_DIM, .nowrap = true);
                        }
                }
                for (int i = 0; i < P.nproj && file_mode; i++) if (project_row(ui, i, P.nhits + i)) chosen = P.nhits + i;   /* after the files */
            }
        }
    }
    if (chosen >= 0 && P.open) choose(root, chosen);
}

/* self test: the query typed, then Enter */
int ui_picker_test_hits(void) { return P.nhits; }
int ui_picker_test_projects(int64_t *first) { if (first) *first = P.nproj ? P.proj[0] : 0; return P.nproj; }   /* self test: the projects among them */
void ui_picker_test_sel(int at) { P.sel = at; }   /* self test: the rows it lists */
void ui_picker_test_query(const char *q) { yb_snprintf(P.query, sizeof P.query, "%s", q); P.sel = 0; }
void ui_picker_test_enter(void) {
    int64_t root = model_view_root();
    if (!P.open || (!root && P.query[0] != '>' && P.query[0] != '#')) return;
    if (P.query[0] == '>') rank_commands();
    else if (P.query[0] == '@') rank_symbols();   /* as the picker ranks what it shows */
    else if (P.query[0] == '*') rank_bookmarks();
    else if (P.query[0] == '!') rank_problems();
    else if (P.query[0] == '#') rank_projects(P.query + 1, PICKER_ROWS);
    else if (P.query[0] != ':') { rank_projects(P.query, PICKER_PROJECTS); rank(true); }
    choose(root, P.sel);
}

/* self test: the card's look as drawn last, and frames drawn so far */
int ui_picker_test_motion(float *opacity, float *scale) { *opacity = last_opacity; *scale = last_scale; return drawn_frames; }
void ui_picker_test_close(cui_ctx *ui) { picker_close(ui); }
/* the files quick open lists from: asked now (IX is this frame's, a new version may have come since) */
int ui_picker_test_index(void) {
    const ui_paths *ix = P.open ? model_file_index(model_view_root(), YC_PRIO_VISIBLE, NULL) : NULL;
    return ix ? ix->nfiles : 0;
}
bool ui_picker_test_has_keys(void) { return P.has_keys; }
