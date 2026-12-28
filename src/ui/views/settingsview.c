/* The settings window (⌘,, the sidebar's gear), after Winc's settings card
 * (crates/winc-app/src/view/settings.rs, layout/settings.rs, theme.rs SETTINGS_*; Apache-2.0):
 * a modal card over the whole window, the pages at the left under a search field, at the right
 * "Settings › Page" and the close button over the page's sections. Larger than Winc's (800 x 560):
 * ycode's pages hold more than an editor's (agents, and pages to come), 1040 x 720 at most.
 *
 * Most rows come from one table (ROWS): which page and section, the name and its description, the
 * setting (settings.h) and its control. The search field lists the rows whose name or description
 * has the query, grouped by page, and the pages and tabs whose name has it. A page that is more than
 * rows (agents, shortcuts, about) builds itself after its table rows; new pages add an entry to PAGES
 * and either.
 *
 * The left column lists NAV, not PAGES: an entry shows one or more of the pages (SET_PAGE_*, the ids
 * ui_settings_open takes), one after another (Editor and Files) or as tabs over the body, outside
 * its scroll (Agents: CLIs, Accounts, Usage, Roles). */
#include "ui/ui_internal.h"
#include "proto/envname.h"
#include "ui/servers.h"
#include "syntax/syntax.h"
#include "client/res.h"
#include "os/autostart.h"
#include "os/daemon.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>
#include <ctype.h>

#ifndef YCODE_VERSION_TEXT   /* CMake sets it from the project's version */
#define YCODE_VERSION_TEXT "dev"
#endif

#define CARD_W 1040.0f
#define CARD_H 720.0f
#define NAV_W 240.0f            /* SETTINGS_NAV_W */
#define HEADER_H 52.0f          /* SETTINGS_HEADER */
#define BODY_PAD 20.0f          /* SETTINGS_PAD */
#define GROUP_GAP 16.0f         /* SETTINGS_GROUP_GAP */

enum { CTL_SWITCH, CTL_STEPPER, CTL_SEGMENTED, CTL_SELECT, CTL_FONT, CTL_LOGIN, CTL_THEME_LIGHT, CTL_THEME_DARK, CTL_THEME_FILES, CTL_TEXT, CTL_SHELL, CTL_SYNTAX_FILES, CTL_TRANSLATE };   /* CTL_TRANSLATE: the reply translation's (a PREF_TEXT_TR_*), the errands' (PREF_TEXT_ER_*) */   /* CTL_SYNTAX_FILES: the user's language files (Y4) */   /* CTL_SHELL: the terminal's shell (PREF_TEXT_TERM_SHELL) */   /* CTL_TEXT: pref is a PREF_TEXT_* */   /* CTL_LOGIN: the system's (os/autostart.h), no PREF */

typedef struct {
    int page, section;          /* SET_PAGE_*, the section's title (TR_*) */
    int label, desc;            /* TR_*; desc -1 none */
    int pref, control;          /* PREF_*, CTL_* */
} row_def;

static void text_row(cui_ctx *ui, const row_def *r);
static void shell_row(cui_ctx *ui, const row_def *r);
static void tr_row(cui_ctx *ui, const row_def *r);

static const row_def ROWS[] = {
    { SET_PAGE_GENERAL, TR_settings_group_language, TR_settings_language, -1, PREF_LANGUAGE, CTL_SELECT },
    { SET_PAGE_GENERAL, TR_settings_group_chat, TR_settings_followup, TR_settings_followup_desc, PREF_FOLLOWUP, CTL_SEGMENTED },
    { SET_PAGE_GENERAL, TR_settings_group_chat, TR_settings_notify, TR_settings_notify_desc, PREF_NOTIFY, CTL_SWITCH },
    { SET_PAGE_GENERAL, TR_settings_group_chat, TR_settings_notify_failed, TR_settings_notify_failed_desc, PREF_NOTIFY_FAILED, CTL_SWITCH },
    { SET_PAGE_GENERAL, TR_settings_group_chat, TR_settings_notify_waiting, TR_settings_notify_waiting_desc, PREF_NOTIFY_WAITING, CTL_SWITCH },
    { SET_PAGE_GENERAL, TR_settings_group_chat, TR_settings_density, TR_settings_density_desc, PREF_TOOL_DENSITY, CTL_SEGMENTED },
    { SET_PAGE_GENERAL, TR_settings_page_files, TR_settings_file_picker, TR_settings_file_picker_desc, PREF_FILE_PICKER, CTL_SEGMENTED },
    { SET_PAGE_GENERAL, TR_settings_group_startup, TR_settings_tray_icon, TR_settings_tray_icon_desc, PREF_TRAY_ICON, CTL_SWITCH },
    { SET_PAGE_GENERAL, TR_settings_group_startup, TR_settings_login, TR_settings_login_desc, -1, CTL_LOGIN },
    { SET_PAGE_GENERAL, TR_settings_group_updates, TR_settings_update_check, TR_settings_update_check_desc, PREF_UPDATE_CHECK, CTL_SWITCH },
    { SET_PAGE_GENERAL, TR_settings_group_updates, TR_settings_update_auto, TR_settings_update_auto_desc, PREF_UPDATE_AUTO, CTL_SWITCH },
    { SET_PAGE_GENERAL, TR_settings_group_updates, TR_settings_update_channel, TR_settings_update_channel_desc, PREF_UPDATE_CHANNEL, CTL_SEGMENTED },
    { SET_PAGE_AGENTS, TR_settings_group_errands, TR_settings_tr_agent, TR_settings_er_agent_desc, PREF_TEXT_ER_AGENT, CTL_TRANSLATE },
    { SET_PAGE_AGENTS, TR_settings_group_errands, TR_settings_tr_model, TR_settings_er_model_desc, PREF_TEXT_ER_MODEL, CTL_TRANSLATE },
    { SET_PAGE_AGENTS, TR_settings_group_errands, TR_settings_tr_effort, -1, PREF_TEXT_ER_EFFORT, CTL_TRANSLATE },
    { SET_PAGE_AGENTS, TR_settings_group_intros, TR_settings_intros_auto, TR_settings_intros_auto_desc, PREF_INTROS_AUTO, CTL_SWITCH },
    { SET_PAGE_AGENTS, TR_settings_group_translation, TR_settings_tr_agent, TR_settings_tr_agent_desc, PREF_TEXT_TR_AGENT, CTL_TRANSLATE },
    { SET_PAGE_AGENTS, TR_settings_group_translation, TR_settings_tr_model, TR_settings_tr_model_desc, PREF_TEXT_TR_MODEL, CTL_TRANSLATE },
    { SET_PAGE_AGENTS, TR_settings_group_translation, TR_settings_tr_effort, -1, PREF_TEXT_TR_EFFORT, CTL_TRANSLATE },
    { SET_PAGE_AGENTS, TR_settings_group_translation, TR_settings_tr_lang, TR_settings_tr_lang_desc, PREF_TEXT_TR_LANG, CTL_TRANSLATE },
    { SET_PAGE_AGENTS, TR_settings_group_translation, TR_settings_tr_send, TR_settings_tr_send_desc, PREF_TRANSLATE_SEND, CTL_SWITCH },
    { SET_PAGE_AGENTS, TR_settings_group_translation, TR_settings_tr_send_lang, TR_settings_tr_send_lang_desc, PREF_TEXT_TR_SEND_LANG, CTL_TRANSLATE },
    { SET_PAGE_ROLES, TR_settings_group_bots, TR_settings_bots, TR_settings_bots_desc, PREF_BOTS, CTL_SWITCH },   /* (12-10; above the roles) */
    { SET_PAGE_MCP, TR_settings_group_agent_tools, TR_settings_agent_tools, TR_settings_agent_tools_desc, PREF_AGENT_TOOLS, CTL_SWITCH },
    { SET_PAGE_MCP, TR_settings_group_agent_tools, TR_settings_named_no_ask, TR_settings_named_no_ask_desc, PREF_NAMED_NO_ASK, CTL_SWITCH },
    { SET_PAGE_MCP, TR_settings_group_agent_tools, TR_settings_started_at_once, TR_settings_started_at_once_desc, PREF_STARTED_AT_ONCE, CTL_STEPPER },
    { SET_PAGE_MCP, TR_settings_group_agent_tools, TR_settings_unattended_ask, TR_settings_unattended_ask_desc, PREF_UNATTENDED_ASK, CTL_STEPPER },
    { SET_PAGE_MCP, TR_settings_group_agent_tools, TR_settings_still_ask, TR_settings_still_ask_desc, PREF_TEXT_STILL_ASK, CTL_TEXT },   /* batch 15 AA4 */
    { SET_PAGE_MCP, TR_settings_group_agent_tools, TR_settings_run_turns, TR_settings_run_turns_desc, PREF_RUN_TURNS, CTL_STEPPER },
    { SET_PAGE_MCP, TR_settings_group_agent_tools, TR_settings_run_minutes, TR_settings_run_minutes_desc, PREF_RUN_MINUTES, CTL_STEPPER },
    { SET_PAGE_MCP, TR_settings_group_agent_tools, TR_settings_run_tokens, TR_settings_run_tokens_desc, PREF_RUN_TOKENS_K, CTL_STEPPER },
    { SET_PAGE_APPEARANCE, TR_settings_group_theme, TR_settings_theme, -1, PREF_THEME, CTL_SEGMENTED },
    { SET_PAGE_APPEARANCE, TR_settings_group_theme, TR_settings_look_light, TR_settings_look_light_desc, -1, CTL_THEME_LIGHT },
    { SET_PAGE_APPEARANCE, TR_settings_group_theme, TR_settings_look_dark, TR_settings_look_dark_desc, -1, CTL_THEME_DARK },
    { SET_PAGE_APPEARANCE, TR_settings_group_theme, TR_settings_look_files, TR_settings_look_files_desc, -1, CTL_THEME_FILES },
    { SET_PAGE_APPEARANCE, TR_settings_group_layout, TR_settings_layout, TR_settings_layout_desc, PREF_LAYOUT, CTL_SEGMENTED },
    { SET_PAGE_APPEARANCE, TR_settings_group_layout, TR_settings_dock, TR_settings_dock_ide_desc, PREF_DOCK_IDE, CTL_SEGMENTED },
    { SET_PAGE_APPEARANCE, TR_settings_group_layout, TR_settings_dock, TR_settings_dock_bench_desc, PREF_DOCK_BENCH, CTL_SEGMENTED },
    { SET_PAGE_APPEARANCE, TR_settings_group_layout, TR_settings_dock_at, TR_settings_dock_at_desc, PREF_DOCK_AT, CTL_SEGMENTED },
    { SET_PAGE_APPEARANCE, TR_settings_group_layout, TR_settings_dock_tiles, TR_settings_dock_tiles_desc, PREF_DOCK_TILES, CTL_SEGMENTED },
    { SET_PAGE_APPEARANCE, TR_settings_group_layout, TR_settings_dock_spaces, TR_settings_dock_spaces_desc, PREF_DOCK_SPACES, CTL_SWITCH },
    { SET_PAGE_APPEARANCE, TR_settings_group_layout, TR_settings_threads_shown, TR_settings_threads_shown_desc, PREF_THREADS_SHOWN, CTL_STEPPER },
    { SET_PAGE_APPEARANCE, TR_settings_group_interface, TR_settings_zoom, TR_settings_zoom_desc, PREF_UI_ZOOM, CTL_SELECT },
    { SET_PAGE_APPEARANCE, TR_settings_group_interface, TR_settings_animations, TR_settings_animations_desc, PREF_ANIMATIONS, CTL_SWITCH },
    { SET_PAGE_APPEARANCE, TR_settings_group_interface, TR_settings_running_glow, TR_settings_running_glow_desc, PREF_RUNNING_GLOW, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_font, TR_settings_editor_font, TR_settings_editor_font_desc, PREF_CODE_FONT, CTL_FONT },
    { SET_PAGE_EDITOR, TR_settings_group_font, TR_settings_editor_size, -1, PREF_CODE_SIZE, CTL_STEPPER },
    { SET_PAGE_EDITOR, TR_settings_group_display, TR_settings_sticky_scroll, TR_settings_sticky_scroll_desc, PREF_STICKY, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_display, TR_settings_selection_spaces, TR_settings_selection_spaces_desc, PREF_SELECTION_SPACES, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_display, TR_settings_suggest, TR_settings_suggest_desc, PREF_SUGGEST, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_display, TR_settings_inline_blame, TR_settings_inline_blame_desc, PREF_INLINE_BLAME, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_typing, TR_settings_auto_close, TR_settings_auto_close_desc, PREF_AUTO_CLOSE, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_typing, TR_settings_continue_comments, TR_settings_continue_comments_desc, PREF_CONTINUE_COMMENTS, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_display, TR_settings_word_complete, TR_settings_word_complete_desc, PREF_WORD_COMPLETE, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_display, TR_settings_smooth_caret, -1, PREF_CARET, CTL_SELECT },
    { SET_PAGE_EDITOR, TR_settings_group_problems, TR_settings_problems, TR_settings_problems_desc, PREF_PROBLEMS, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_problems, TR_settings_problem_tools, TR_settings_problem_tools_desc, PREF_PROBLEM_TOOLS, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_problems, TR_settings_problem_hints, TR_settings_problem_hints_desc, PREF_PROBLEM_HINTS, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_syntax, TR_settings_syntax_files, TR_settings_syntax_files_desc, -1, CTL_SYNTAX_FILES },
    { SET_PAGE_FILES, TR_settings_group_opening, TR_settings_preview_tabs, TR_settings_preview_tabs_desc, PREF_PREVIEW_TABS, CTL_SWITCH },
    { SET_PAGE_FILES, TR_settings_group_opening, TR_settings_md_mode, TR_settings_md_mode_desc, PREF_MD_MODE, CTL_SEGMENTED },
    { SET_PAGE_FILES, TR_settings_group_opening, TR_settings_md_live, TR_settings_md_live_desc, PREF_MD_LIVE, CTL_SWITCH },
    { SET_PAGE_FILES, TR_settings_group_opening, TR_settings_md_toolbar, TR_settings_md_toolbar_desc, PREF_MD_TOOLBAR, CTL_SWITCH },
    { SET_PAGE_FILES, TR_settings_group_opening, TR_settings_net_images, TR_settings_net_images_desc, PREF_NET_IMAGES, CTL_SWITCH },
    { SET_PAGE_TERMINAL, TR_settings_group_font, TR_settings_terminal_font, TR_settings_terminal_font_desc, PREF_TERM_FONT, CTL_FONT },
    { SET_PAGE_TERMINAL, TR_settings_group_font, TR_settings_terminal_size, -1, PREF_TERM_SIZE, CTL_STEPPER },
    { SET_PAGE_TERMINAL, TR_settings_group_shell, TR_settings_term_shell, TR_settings_term_shell_desc, PREF_TEXT_TERM_SHELL, CTL_SHELL },
    { SET_PAGE_TERMINAL, TR_settings_group_layout, TR_settings_term_place, TR_settings_term_place_desc, PREF_TERM_PLACE, CTL_SEGMENTED },
    { SET_PAGE_TERMINAL, TR_settings_group_programs, TR_settings_term_titles, TR_settings_term_titles_desc, PREF_TERM_TITLES, CTL_SWITCH },
    { SET_PAGE_TERMINAL, TR_settings_group_programs, TR_settings_term_notify, TR_settings_term_notify_desc, PREF_TERM_NOTIFY, CTL_SWITCH },
    { SET_PAGE_GIT, TR_settings_group_diff, TR_settings_diff_inline, TR_settings_diff_inline_desc, PREF_DIFF_INLINE, CTL_SWITCH },
    { SET_PAGE_GIT, TR_settings_group_worktrees, TR_settings_wt_start, TR_settings_wt_start_desc, PREF_WT_START, CTL_SEGMENTED },
    { SET_PAGE_GIT, TR_settings_group_worktrees, TR_settings_wt_clean, TR_settings_wt_clean_desc, PREF_WT_CLEAN_DAYS, CTL_STEPPER },
    { SET_PAGE_GIT, TR_settings_group_worktrees, TR_settings_wt_location, TR_settings_wt_location_desc, PREF_TEXT_WT_LOCATION, CTL_TEXT },
    { SET_PAGE_GIT, TR_settings_group_worktrees, TR_settings_wt_prefix, TR_settings_wt_prefix_desc, PREF_TEXT_WT_PREFIX, CTL_TEXT },
};
#define NROWS ((int)(sizeof ROWS / sizeof ROWS[0]))

static const struct { int title; const char *icon; } PAGES[SET_PAGES] = {
    [SET_PAGE_GENERAL] = { TR_settings_page_general, CUI_ICON_SLIDERS_HORIZONTAL },
    [SET_PAGE_APPEARANCE] = { TR_settings_page_appearance, CUI_ICON_PALETTE },
    [SET_PAGE_EDITOR] = { TR_settings_page_editor, CUI_ICON_CODE },
    [SET_PAGE_FILES] = { TR_settings_page_files, CUI_ICON_FOLDER },
    [SET_PAGE_AGENTS] = { TR_settings_page_agents, CUI_ICON_SPARKLES },
    [SET_PAGE_ACCOUNTS] = { TR_settings_page_accounts, CUI_ICON_KEY_ROUND },
    [SET_PAGE_TERMINAL] = { TR_settings_page_terminal, CUI_ICON_SQUARE_TERMINAL },
    [SET_PAGE_ROLES] = { TR_settings_page_roles, CUI_ICON_USERS },
    [SET_PAGE_SKILLS] = { TR_settings_page_skills, CUI_ICON_SPARKLES },
    [SET_PAGE_MCP] = { TR_settings_page_mcp, CUI_ICON_SERVER },
    [SET_PAGE_GIT] = { TR_settings_page_git, CUI_ICON_GIT_BRANCH },
    [SET_PAGE_USAGE] = { TR_settings_page_usage, CUI_ICON_CHART_BAR },
    [SET_PAGE_STORAGE] = { TR_settings_page_storage, CUI_ICON_DATABASE },
    [SET_PAGE_PERMISSIONS] = { TR_settings_page_permissions, CUI_ICON_SHIELD },
    [SET_PAGE_KEYS] = { TR_settings_page_keys, CUI_ICON_KEYBOARD },
    [SET_PAGE_ABOUT] = { TR_settings_page_about, CUI_ICON_INFO },
    [SET_PAGE_SERVERS] = { TR_settings_page_servers, CUI_ICON_SERVER },   /* plan 22: views/serversview.c */
    [SET_PAGE_SRVLOG] = { TR_settings_tab_srvlog, CUI_ICON_SERVER },
    [SET_PAGE_REMOTE] = { TR_settings_page_remote, CUI_ICON_MONITOR },   /* batch 9: views/remoteview.c */
    [SET_PAGE_ENVS] = { TR_settings_page_envs, CUI_ICON_MONITOR },       /* views/envview.c: the environments this computer reaches */
};

/* the left column: each entry its pages (-1 ends), as tabs or one after another; `tab` the page a tab names
 * (TR_*: the Agents page's own tab says "CLIs", not "Agents" again) */
#define NAV_MAX_PAGES 4
static const struct { int title; const char *icon; bool tabs; int pages[NAV_MAX_PAGES]; } NAV[] = {
    { TR_settings_page_general, CUI_ICON_SLIDERS_HORIZONTAL, false, { SET_PAGE_GENERAL, SET_PAGE_PERMISSIONS, -1 } },
    { TR_settings_page_appearance, CUI_ICON_PALETTE, false, { SET_PAGE_APPEARANCE, -1 } },
    { TR_settings_page_editor, CUI_ICON_CODE, false, { SET_PAGE_EDITOR, SET_PAGE_FILES, -1 } },
    { TR_settings_page_agents, CUI_ICON_SPARKLES, true, { SET_PAGE_AGENTS, SET_PAGE_ACCOUNTS, SET_PAGE_USAGE, SET_PAGE_ROLES } },
    { TR_settings_page_terminal, CUI_ICON_SQUARE_TERMINAL, false, { SET_PAGE_TERMINAL, -1 } },
    { TR_settings_page_skills_mcp, CUI_ICON_LAYERS, true, { SET_PAGE_SKILLS, SET_PAGE_MCP, -1 } },
    { TR_settings_page_git, CUI_ICON_GIT_BRANCH, false, { SET_PAGE_GIT, SET_PAGE_STORAGE, -1 } },
    { TR_settings_page_servers, CUI_ICON_SERVER, true, { SET_PAGE_SERVERS, SET_PAGE_SRVLOG, -1 } },
    { TR_settings_page_remote, CUI_ICON_MONITOR, true, { SET_PAGE_REMOTE, SET_PAGE_ENVS, -1 } },
    { TR_settings_page_keys, CUI_ICON_KEYBOARD, false, { SET_PAGE_KEYS, -1 } },
    { TR_settings_page_about, CUI_ICON_INFO, false, { SET_PAGE_ABOUT, -1 } },
};
#define NNAV ((int)(sizeof NAV / sizeof NAV[0]))

static int nav_pages(int n) {
    int k = 0;
    while (k < NAV_MAX_PAGES && NAV[n].pages[k] >= 0) k++;
    return k;
}

/* the entry that shows `page` (each page in exactly one) */
static int nav_of(int page) {
    for (int n = 0; n < NNAV; n++)
        for (int k = 0; k < nav_pages(n); k++) if (NAV[n].pages[k] == page) return n;
    return 0;
}

static int page_title(int page) { return PAGES[page].title; }
static int tab_title(int page) { return page == SET_PAGE_AGENTS ? TR_settings_tab_clis : page == SET_PAGE_REMOTE ? TR_settings_tab_remote_host : page_title(page); }

static struct {
    bool open;
    int page;                   /* SET_PAGE_*: the tab shown, or the entry's first page */
    int tab[(int)(sizeof NAV / sizeof NAV[0])];   /* each tabbed entry's tab last shown (a page) */
    char query[128];
    bool focus_search;          /* the search field takes the keyboard next frame */
    int rows_built;             /* self test */
    float jump, overflow;       /* self test: the body to scroll to (<0 none), its content wider than its view by */
} V;

void ui_settings_open(int page) {
    if (page >= 0 && page < SET_PAGES) {
        int n = nav_of(page);
        V.page = NAV[n].tabs ? page : NAV[n].pages[0];
        if (NAV[n].tabs) V.tab[n] = page;
    }
    if (!V.open) { V.query[0] = 0; V.focus_search = true; }
    V.open = true;
}

bool ui_settings_shown(void) { return V.open; }
int ui_settings_test_rows(void) { return V.rows_built; }
void ui_settings_test_scroll(float y) { V.jump = y; }
float ui_settings_test_overflow(void) { return V.overflow; }
void ui_settings_test_search(const char *q) { yb_snprintf(V.query, sizeof V.query, "%s", q ? q : ""); }
void ui_settings_close(void) { V.open = false; }
void ui_settings_test_close(void) { ui_settings_close(); }

/* ---- the choices' labels, in the current language ---- */

static int choice_labels(int pref, const char **out) {
    switch (pref) {
    case PREF_LANGUAGE:
        out[0] = TR(settings_language_auto);
        out[1] = yc_tr_native_name(YC_TR_EN_US);
        out[2] = yc_tr_native_name(YC_TR_ZH_CN);
        return 3;
    case PREF_THEME:   /* shown as Winc's: System, Light, Dark (see theme_slot) */
        out[0] = TR(settings_theme_system);
        out[1] = TR(settings_theme_light);
        out[2] = TR(settings_theme_dark);
        return 3;
    case PREF_TOOL_DENSITY:
        out[0] = TR(settings_density_all);
        out[1] = TR(settings_density_failed);
        out[2] = TR(settings_density_none);
        return 3;
    case PREF_MD_MODE:
        out[0] = TR(settings_md_mode_source);
        out[1] = TR(settings_md_mode_split);
        out[2] = TR(settings_md_mode_preview);
        return 3;
    case PREF_UI_ZOOM: {   /* "110%": numbers, the same in every language */
        static char pct[UI_ZOOMS][8];
        for (int i = 0; i < UI_ZOOMS; i++) { yb_snprintf(pct[i], sizeof pct[i], "%d%%", ui_zoom_percent(i)); out[i] = pct[i]; }
        return UI_ZOOMS;
    }
    case PREF_FILE_PICKER:
        out[0] = TR(settings_file_picker_system);
        out[1] = TR(settings_file_picker_builtin);
        return 2;
    case PREF_WT_START:
        out[0] = TR(settings_wt_start_head);
        out[1] = TR(settings_wt_start_remote);
        return 2;
    case PREF_UPDATE_CHANNEL:
        out[0] = TR(settings_update_stable);
        out[1] = TR(settings_update_preview);
        return 2;
    case PREF_FOLLOWUP:
        out[0] = TR(settings_followup_queue);
        out[1] = TR(settings_followup_steer);
        return 2;
    case PREF_TERM_PLACE:
        out[0] = TR(settings_term_place_panel);
        out[1] = TR(settings_term_place_bottom);
        return 2;
    case PREF_DOCK_IDE:
        out[0] = TR(settings_dock_off);
        out[1] = TR(settings_dock_side);
        out[2] = TR(settings_dock_bottom);
        out[3] = TR(settings_dock_auto);
        return 4;
    case PREF_DOCK_BENCH:
        out[0] = TR(settings_dock_side);
        out[1] = TR(settings_dock_bottom);
        out[2] = TR(settings_dock_auto);
        return 3;
    case PREF_DOCK_AT:
        out[0] = TR(settings_dock_at_status);
        out[1] = TR(settings_dock_at_composer);
        return 2;
    case PREF_DOCK_TILES:
        out[0] = TR(settings_dock_tiles_solid);
        out[1] = TR(settings_dock_tiles_plain);
        out[2] = TR(settings_dock_tiles_gradient);
        return 3;
    case PREF_LAYOUT:
        out[0] = TR(settings_layout_ide);
        out[1] = TR(settings_layout_thread);
        out[2] = TR(settings_layout_bench);
        return 3;
    case PREF_CARET:
        out[0] = TR(settings_smooth_caret_off);
        out[1] = TR(settings_smooth_caret_snappy);
        out[2] = TR(settings_smooth_caret_gliding);
        return 3;
    }
    return 0;
}

/* the theme's segments run System, Light, Dark; its values light, dark, system */
static int theme_slot(int v) { return v == 2 ? 0 : v + 1; }
static int theme_value(int slot) { return slot == 0 ? 2 : slot - 1; }

/* ---- a font: picked from the families installed here (fontlist.c), searched by name ---- */

#define FONT_FIELD_W 260.0f
#define FONT_ROWS 12         /* the list's height in rows; more scroll */
#define FONT_MENU_ROW 24.0f  /* the menu look's row (look.c) */

static struct { char query[64]; int open_pref; double since; } FP = { "", -1, 0 };
static struct { int pref; char family[128]; bool pick; int menu_pref; int menu; char query[64]; int rows; } font_test = { .menu_pref = -1 };   /* self test */

/* self test: that font's menu opened (query NULL: closed), the query typed once it is; rows built last frame */
void ui_settings_test_font_menu(int pref, const char *query) {
    font_test.menu_pref = pref;
    font_test.menu = query ? 1 : 2;
    yb_snprintf(font_test.query, sizeof font_test.query, "%s", query ? query : "");
}
int ui_settings_test_font_rows(void) { return font_test.rows; }

void ui_settings_test_font(int pref, const char *family) {
    font_test.pref = pref;
    yb_snprintf(font_test.family, sizeof font_test.family, "%s", family ? family : "");
    font_test.pick = true;
}

static bool font_matches(const char *s, const char *q) {
    if (!q[0]) return true;
    for (; *s; s++) {
        size_t i = 0;
        while (q[i] && s[i] && tolower((unsigned char)s[i]) == tolower((unsigned char)q[i])) i++;
        if (!q[i]) return true;
    }
    return false;
}

/* what the field says: the family, or the default, and why it is not in use when it is not */
static void font_label(int pref, char *out, size_t cap) {
    const ui_font_pref *f = ui_pref_font(pref);
    int slot = pref == PREF_TERM_FONT ? UI_FONT_TERM : UI_FONT_CODE;
    if (!f->family[0]) {
        const char *def = ui_fonts_default_family();
        if (slot == UI_FONT_TERM) yb_snprintf(out, cap, "%s", TR(settings_font_follow_editor));
        else if (def[0]) TRF(out, cap, settings_font_default, TS("name", def));
        else yb_snprintf(out, cap, "%s", TR(settings_font_default_plain));
        return;
    }
    switch (ui_fonts_status(slot)) {
    case UI_FONT_MISSING: TRF(out, cap, settings_font_missing, TS("name", f->family)); break;
    case UI_FONT_FULL: TRF(out, cap, settings_font_later, TS("name", f->family)); break;
    case UI_FONT_PENDING: TRF(out, cap, settings_font_finding, TS("name", f->family)); break;
    default: yb_snprintf(out, cap, "%s", f->family);
    }
}

/* the menu: a search field, the default, then the monospaced families and the others, each under its
 * label; only the rows in view are built (a Mac has several hundred families) */
static void font_menu(cui_ctx *ui, int pref, bool opened) {
    const ui_font_pref *cur = ui_pref_font(pref);
    if (opened) { FP.query[0] = 0; FP.since = cui_time(ui); ui_font_families_scan(); }
    else if (font_test.query[0]) { yb_snprintf(FP.query, sizeof FP.query, "%s", font_test.query); font_test.query[0] = 0; }
    cui_box(ui, .width = CUI_FILL, .pad_left = 4, .pad_right = 4, .pad_bottom = 4) {
        kit_search_field(ui, "font-search", FP.query, sizeof FP.query, TR(settings_font_search), true, NULL);
    }
    int n = 0;
    bool busy = false;
    const ui_font_family *fam = ui_font_families(&n, &busy);
    if (!fam) {   /* the first scan: rows of skeleton, the default still there to pick */
        if (kit_menu_item(ui, pref == PREF_TERM_FONT ? TR(settings_font_follow_editor) : TR(settings_font_default_plain), .checked = !cur->family[0]))
            ui_pref_set_font(pref, NULL, NULL, 0);
        kit_skeleton(ui, "font-skeleton", 6, FONT_MENU_ROW, 8, FP.since);
        cui_request_wakeup(ui, 0.1f);
        return;
    }
    /* the rows: -1 the default, -2 the monospaced label, -3 the others' label, i >= 0 family i */
    int *rows = cui_frame_alloc(ui, sizeof *rows * (size_t)(n + 3));
    int nr = 0, at = -1, nmono = 0, nother = 0;
    if (!FP.query[0]) rows[nr++] = -1;
    for (int i = 0; i < n; i++) if (fam[i].mono && font_matches(fam[i].name, FP.query)) nmono++;
    for (int i = 0; i < n; i++) if (!fam[i].mono && font_matches(fam[i].name, FP.query)) nother++;
    for (int pass = 0; pass < 2; pass++) {
        if (!(pass ? nother : nmono)) continue;
        rows[nr++] = pass ? -3 : -2;
        for (int i = 0; i < n; i++) {
            if (fam[i].mono == (pass != 0) || !font_matches(fam[i].name, FP.query)) continue;
            if (!strcmp(fam[i].name, cur->family)) at = nr;
            rows[nr++] = i;
        }
    }
    if (!cur->family[0] && !FP.query[0]) at = 0;
    if (nr == 0) { kit_menu_item(ui, TR(settings_font_none), .disabled = true); return; }
    int shown = nr < FONT_ROWS ? nr : FONT_ROWS, first = 0, last = 0;
    if (opened && at >= shown) cui_scroll_jump(ui, "font-list", (float)(at - shown / 2) * FONT_MENU_ROW);   /* the chosen one in view */
    kit_menu_keep_check_column(ui);
    cui_virtual_list(ui, "font-list", nr, FONT_MENU_ROW, CUI_PX((float)shown * FONT_MENU_ROW), &first, &last) {
        font_test.rows = last - first;
        for (int r = first; r < last; r++) {
            int k = rows[r];
            cui_push_id_int(ui, r);
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(FONT_MENU_ROW)) {
                if (k == -1) {
                    char label[192];
                    yb_snprintf(label, sizeof label, "%s", "");
                    if (pref == PREF_TERM_FONT) yb_snprintf(label, sizeof label, "%s", TR(settings_font_follow_editor));
                    else if (ui_fonts_default_family()[0]) TRF(label, sizeof label, settings_font_default, TS("name", ui_fonts_default_family()));
                    else yb_snprintf(label, sizeof label, "%s", TR(settings_font_default_plain));
                    if (kit_menu_item(ui, label, .checked = !cur->family[0])) ui_pref_set_font(pref, NULL, NULL, 0);
                } else if (k == -2) kit_menu_label(ui, TR(settings_font_mono));
                else if (k == -3) kit_menu_label(ui, TR(settings_font_other));
                else if (kit_menu_item(ui, fam[k].name, .checked = !strcmp(fam[k].name, cur->family)))
                    ui_pref_set_font(pref, fam[k].name, fam[k].path, fam[k].face);
            }
            cui_pop_id(ui);
        }
    }
}

static void font_control(cui_ctx *ui, int pref) {
    if (font_test.pick && font_test.pref == pref) {   /* self test */
        const ui_font_family *f = ui_font_family_find(font_test.family);
        if (!font_test.family[0]) ui_pref_set_font(pref, NULL, NULL, 0);
        else if (f) ui_pref_set_font(pref, f->name, f->path, f->face);
        font_test.pick = false;
    }
    char label[192];
    font_label(pref, label, sizeof label);
    char id[24];
    yb_snprintf(id, sizeof id, "font-%d", pref);
    cui_box(ui, .width = CUI_PX(FONT_FIELD_W)) {
        if (font_test.menu && font_test.menu_pref == pref) {   /* self test */
            char mid[40];
            yb_snprintf(mid, sizeof mid, "%s-menu", id);
            if (font_test.menu == 1) cui_popover_open(ui, mid);
            else cui_popover_close(ui, mid);
            font_test.menu = 0;
        }
        bool open = false;
        kit_select_field(ui, id, label) {
            open = true;
            font_menu(ui, pref, FP.open_pref != pref);
            FP.open_pref = pref;
        }
        if (!open && FP.open_pref == pref) FP.open_pref = -1;
    }
}

/* ---- a row ---- */

/* start at login: the system's state is the truth, read when the settings come into view (a file under HOME: not each
 * frame), set at once when switched (docs/design/product/tray-resident.md) */
static void login_row(cui_ctx *ui, const row_def *r) {
    static bool on;
    static unsigned long seen;
    unsigned long f = cui_frame_count(ui);
    if (f - seen > 2) on = yb_autostart_get(NULL);
    seen = f;
    kit_setting_begin_ex(ui, "set-login", yc_tr(r->label), &(kit_setting_opts){ .description = yc_tr(r->desc) });
    if (kit_switch(ui, "switch", on)) {
        char *self = yb_self_exe();   /* `ycode --core`: the core and its tray, no window */
        if (self && yb_autostart_set(!on, self)) on = !on;
        free(self);
    }
    kit_setting_end(ui);
}

/* S6: a look's theme, from the built-in one and the files' of that look (look/userthemes.c); one chosen that is gone
 * says so and stays chosen (its file back, it back) */
static const char *theme_label(const kit_theme_tokens *t) {
    if (!strcmp(t->id, "night")) return TR(settings_look_builtin_dark);
    if (!strcmp(t->id, "day")) return TR(settings_look_builtin_light);
    return t->name[0] ? t->name : t->id;
}

static int theme_menu_test = -1;   /* self test: the look whose theme menu opens next frame */
void ui_settings_test_theme_menu(bool dark) { theme_menu_test = dark; }

static void theme_row(cui_ctx *ui, const row_def *r, bool dark) {
    const char *chosen = ui_pref_theme(dark);
    const kit_theme_tokens *cur = chosen[0] ? kit_theme_find(chosen) : NULL;
    bool gone = chosen[0] && (!cur || cur->dark != dark);
    char desc[300];
    if (gone) TRF(desc, sizeof desc, settings_look_gone, TS("id", chosen));
    kit_setting_begin_ex(ui, dark ? "set-theme-dark" : "set-theme-light", yc_tr(r->label),
                         &(kit_setting_opts){ .description = gone ? desc : yc_tr(r->desc), .reset = chosen[0] != 0 });
    const char *shown = cur && cur->dark == dark ? theme_label(cur) : theme_label(kit_theme_default(dark));
    cui_box(ui, .width = CUI_PX(220)) {
        if (theme_menu_test == (int)dark) { cui_popover_open(ui, "theme-menu"); theme_menu_test = -1; }   /* self test */
        kit_select_field(ui, "theme", shown) {
            for (int i = 0; i < kit_theme_count(); i++) {
                const kit_theme_tokens *t = kit_theme_at(i);
                if (t->dark != dark) continue;
                cui_push_id_int(ui, i);
                bool is_default = t == kit_theme_default(dark);
                bool on = cur ? t == cur : is_default;
                if (kit_menu_item(ui, theme_label(t), .checked = on)) ui_pref_set_theme(dark, is_default ? "" : t->id);
                cui_pop_id(ui);
            }
        }
    }
    if (kit_setting_end(ui)) ui_pref_set_theme(dark, "");
}

static void theme_files_row(cui_ctx *ui, const row_def *r) {
    kit_setting_begin_ex(ui, "set-theme-files", yc_tr(r->label), &(kit_setting_opts){ .description = yc_tr(r->desc) });
    cui_row(ui, .gap = 12, .align = CUI_ALIGN_CENTER) {
        if (kit_link(ui, "themes-open", TR(settings_look_open))) ui_cmd(CMD_THEMES_REVEAL, 0, 0, NULL, NULL, 0, 0);
        if (kit_link(ui, "themes-new", TR(settings_look_new))) ui_cmd(CMD_THEME_NEW, 0, 0, NULL, NULL, 0, 0);
    }
    kit_setting_end(ui);
    const char *name, *why;
    int nbad = ui_themes_bad(-1, &name, &why);
    for (int i = 0; i < nbad; i++) {   /* the files that did not load, as the parser said (an outside file's own words) */
        ui_themes_bad(i, &name, &why);
        cui_push_id_int(ui, i);
        cui_box(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 2) {
            char line[400];
            yb_snprintf(line, sizeof line, "%s: %s", name, why);
            kit_text(ui, line, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        }
        cui_pop_id(ui);
    }
    if (ui_themes_more()) cui_box(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 2) { kit_text(ui, TRS(settings_look_more, TN("n", ui_themes_more())), .small = true, .tone = KIT_TONE_DIM, .fill = true); }
}

/* Y4: what became of a language file, in the person's language */
static void syntax_file_says(const yb_syn_file_result *f, char *out, size_t cap) {
    yc_targ id = TS("id", f->id), field = TS("field", f->field), value = TS("value", f->value);
    switch (f->code) {
    case YB_SYNF_OK: if (f->changed_builtin) TRF(out, cap, syntax_ok_builtin, id); else TRF(out, cap, syntax_ok, id); break;
    case YB_SYNF_TOO_LARGE: yb_snprintf(out, cap, "%s", TR(syntax_too_large)); break;
    case YB_SYNF_JSON: TRF(out, cap, syntax_json, TN("line", f->line), value); break;
    case YB_SYNF_ID: yb_snprintf(out, cap, "%s", TR(syntax_id)); break;
    case YB_SYNF_UNKNOWN_KEY: if (f->field[0]) TRF(out, cap, syntax_unknown_key_in, field, value); else TRF(out, cap, syntax_unknown_key, value); break;
    case YB_SYNF_TYPE: TRF(out, cap, syntax_type, field); break;
    case YB_SYNF_LOCKED: TRF(out, cap, syntax_locked, field); break;
    case YB_SYNF_TOO_MANY: TRF(out, cap, syntax_too_many, field); break;
    case YB_SYNF_TOO_LONG: TRF(out, cap, syntax_too_long, field, value); break;
    case YB_SYNF_EMPTY: TRF(out, cap, syntax_empty, field); break;
    case YB_SYNF_WORD: TRF(out, cap, syntax_word, field, value); break;
    case YB_SYNF_BASE: TRF(out, cap, syntax_base, value); break;
    case YB_SYNF_CLASH: TRF(out, cap, syntax_clash, value); break;
    case YB_SYNF_MERGE: TRF(out, cap, syntax_merge, value); break;
    case YB_SYNF_DUP: TRF(out, cap, syntax_dup, id); break;
    case YB_SYNF_FULL: yb_snprintf(out, cap, "%s", TR(syntax_full)); break;
    default: TRF(out, cap, syntax_value, field, value); break;
    }
}

static void syntax_files_row(cui_ctx *ui, const row_def *r) {
    kit_setting_begin_ex(ui, "set-syntax-files", yc_tr(r->label), &(kit_setting_opts){ .description = yc_tr(r->desc) });
    cui_row(ui, .gap = 12, .align = CUI_ALIGN_CENTER) {
        if (kit_link(ui, "syntax-open", TR(settings_look_open))) ui_cmd(CMD_SYNTAX, 0, 0, NULL, NULL, YC_SYNTAX_REVEAL, 0);
        if (kit_link(ui, "syntax-new", TR(settings_syntax_new))) ui_cmd(CMD_SYNTAX, 0, 0, NULL, NULL, YC_SYNTAX_NEW, 0);
    }
    kit_setting_end(ui);
    const yb_syn_file_result *files;
    int n = ui_syntax_files(&files);
    for (int i = 0; i < n; i++) {   /* each file: the language it made, or why not */
        cui_push_id_int(ui, i);
        cui_box(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 2) {
            char says[300], line[420];
            syntax_file_says(&files[i], says, sizeof says);
            yb_snprintf(line, sizeof line, "%s: %s", files[i].file, says);
            kit_text(ui, line, .small = true, .tone = files[i].code == YB_SYNF_OK ? KIT_TONE_DIM : KIT_TONE_WARNING, .fill = true);
        }
        cui_pop_id(ui);
    }
    if (ui_syntax_more()) cui_box(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 2) { kit_text(ui, TRS(settings_syntax_more, TN("n", ui_syntax_more())), .small = true, .tone = KIT_TONE_DIM, .fill = true); }
}

static void build_row(cui_ctx *ui, int i) {
    const row_def *r = &ROWS[i];
    if (r->control == CTL_LOGIN) { login_row(ui, r); return; }
    if (r->control == CTL_THEME_LIGHT || r->control == CTL_THEME_DARK) { theme_row(ui, r, r->control == CTL_THEME_DARK); V.rows_built++; return; }
    if (r->control == CTL_THEME_FILES) { theme_files_row(ui, r); V.rows_built++; return; }
    if (r->control == CTL_SYNTAX_FILES) { syntax_files_row(ui, r); V.rows_built++; return; }
    if (r->control == CTL_TEXT) { text_row(ui, r); V.rows_built++; return; }
    if (r->control == CTL_SHELL) { shell_row(ui, r); V.rows_built++; return; }
    if (r->control == CTL_TRANSLATE) { tr_row(ui, r); V.rows_built++; return; }
    const ui_pref_def *d = ui_pref_info(r->pref);
    char id[32];
    yb_snprintf(id, sizeof id, "set-%s", d->key);
    int v = ui_pref(r->pref);
    kit_setting_begin_ex(ui, id, yc_tr(r->label), &(kit_setting_opts){ .description = r->desc >= 0 ? yc_tr(r->desc) : NULL, .reset = ui_pref_changed(r->pref) });
    switch (r->control) {
    case CTL_SWITCH:
        if (kit_switch(ui, "switch", v != 0)) ui_pref_set(r->pref, !v);
        break;
    case CTL_STEPPER:
        if (kit_stepper(ui, "stepper", &v, d->min, d->max, 1)) ui_pref_set(r->pref, v);
        break;
    case CTL_SEGMENTED: {
        const char *labels[8];
        int n = choice_labels(r->pref, labels), slot = r->pref == PREF_THEME ? theme_slot(v) : v;
        if (kit_segmented(ui, "segments", labels, n, &slot)) ui_pref_set(r->pref, r->pref == PREF_THEME ? theme_value(slot) : slot);
        break;
    }
    case CTL_SELECT: {
        const char *labels[8];
        int n = choice_labels(r->pref, labels);
        if (kit_select(ui, "select", labels, n, &v, 160)) ui_pref_set(r->pref, v);
        break;
    }
    case CTL_FONT:
        font_control(ui, r->pref);
        break;
    }
    if (kit_setting_end(ui)) ui_pref_reset(r->pref);
    V.rows_built++;
}

/* a text setting (worktree step 3): typed, kept on Return or when the field is left; its reset back to the default */
static void text_row(cui_ctx *ui, const row_def *r) {
    static char buf[PREF_TEXTS][1024];
    static bool editing[PREF_TEXTS];
    int k = r->pref;
    if (!editing[k]) yb_snprintf(buf[k], sizeof buf[k], "%s", ui_pref_text(k));
    char id[32];
    yb_snprintf(id, sizeof id, "set-text-%d", k);
    kit_setting_begin_ex(ui, id, yc_tr(r->label), &(kit_setting_opts){ .description = r->desc >= 0 ? yc_tr(r->desc) : NULL, .reset = ui_pref_text(k)[0] != 0 });
    cui_column(ui, .width = CUI_PX(260)) {
        int f = kit_input(ui, "text", buf[k], sizeof buf[k], .framed = true,
                          .placeholder = k == PREF_TEXT_WT_PREFIX ? "ycode/" : TR(settings_wt_location_default));
        if (f & CUI_FOCUSED) editing[k] = true;
        if ((f & CUI_SUBMITTED) || (f & CUI_BLURRED)) { editing[k] = false; if (strcmp(buf[k], ui_pref_text(k))) ui_pref_set_text(k, buf[k]); }
    }
    if (kit_setting_end(ui)) { ui_pref_set_text(k, NULL); editing[k] = false; }
}

/* the terminal's shell: a field with the one chosen (or the default, named), its menu the shells installed (RK_SHELLS:
 * the default first) and a field for any other (a path, or a name on the PATH; Return takes it). New terminals use it;
 * the ones open keep theirs. */
static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *c = path; *c; c++) if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

static void shell_row(cui_ctx *ui, const row_def *r) {
    static char custom[1024];
    bool close = false;
    const char *cur = ui_pref_text(PREF_TEXT_TERM_SHELL);
    const ui_res *res = ui_res_use(ui_rkey(RK_SHELLS, 0), YC_PRIO_VISIBLE);
    const char *list = res && res->blob ? res->blob : "";
    char def[512] = "";
    size_t dl = strcspn(list, "\n");
    if (dl < sizeof def) { memcpy(def, list, dl); def[dl] = 0; }
    char label[600];
    if (cur[0]) yb_snprintf(label, sizeof label, "%s", cur);
    else if (def[0]) TRF(label, sizeof label, settings_term_shell_default, TS("name", base_name(def)));
    else yb_snprintf(label, sizeof label, "%s", TR(settings_term_shell_default_plain));
    kit_setting_begin_ex(ui, "set-term-shell", yc_tr(r->label), &(kit_setting_opts){ .description = yc_tr(r->desc), .reset = cur[0] != 0 });
    cui_box(ui, .width = CUI_PX(FONT_FIELD_W)) {
        kit_select_field(ui, "shell", label) {
            cui_box(ui, .width = CUI_FILL, .pad_left = 4, .pad_right = 4, .pad_bottom = 4) {
                int f = kit_input(ui, "shell-custom", custom, sizeof custom, .framed = true, .placeholder = TR(settings_term_shell_custom));
                if ((f & CUI_SUBMITTED) && custom[0]) { ui_pref_set_text(PREF_TEXT_TERM_SHELL, custom); custom[0] = 0; close = true; }
            }
            if (kit_menu_item(ui, label[0] && !cur[0] ? label : TR(settings_term_shell_default_plain), .checked = !cur[0])) ui_pref_set_text(PREF_TEXT_TERM_SHELL, NULL);
            bool cur_listed = !cur[0];
            int i = 0;
            for (const char *p = list + dl + (list[dl] == '\n'); *p && i < 24; i++) {   /* the others (the default is above) */
                size_t n = strcspn(p, "\n");
                char path[512];
                if (n < sizeof path) {
                    memcpy(path, p, n);
                    path[n] = 0;
                    bool on = !strcmp(path, cur);
                    cur_listed |= on;
                    cui_push_id_int(ui, i);
                    if (kit_menu_item(ui, path, .checked = on)) ui_pref_set_text(PREF_TEXT_TERM_SHELL, path);
                    cui_pop_id(ui);
                }
                p += n + (p[n] == '\n');
            }
            if (!cur_listed) kit_menu_item(ui, cur, .checked = true);   /* typed: shown as the one in use */
        }
        if (close) cui_popover_close(ui, "shell-menu");   /* (kit_select_field's menu: its id and "-menu") */
    }
    if (kit_setting_end(ui)) ui_pref_set_text(PREF_TEXT_TERM_SHELL, NULL);
}

/* ---- the reply translation (docs/design/agent/translation.md TR8) ----
 * The agent: "" automatic (the core's: Claude, else the first Claude or Codex one installed), or one of those (a profile
 * too); the model and level go with it (RK_AGENTOPTS, as the composer's), "" the cheapest and the lowest; the language ""
 * the interface's. Changing the agent clears the model and level. The errands' (docs/design/group/errand.md ER3) are the same
 * three rows with their own settings, without the endpoints asked directly: those have no tools to look with. */
#define TR_CHOICES 128   /* an option's choices listed; more are left out */
typedef struct { char path[256]; uint64_t ver; int n; char *value[TR_CHOICES], *name[TR_CHOICES]; } tr_options;
static tr_options tr_opt[4];   /* the models, the levels; the errands' */

static void tr_options_clear(tr_options *o) {
    for (int k = 0; k < o->n; k++) { free(o->value[k]); free(o->name[k]); }
    o->n = 0;
}

/* the choices of the option of this category in RK_AGENTOPTS at path, decoded when its version changes */
static const tr_options *tr_choices(int which, const char *path, const char *category) {
    tr_options *o = &tr_opt[which];
    const ui_res *r = ui_res_use((yc_rkey){ RK_AGENTOPTS, 0, 0, path }, YC_PRIO_VISIBLE);
    if (strcmp(o->path, path)) { tr_options_clear(o); yb_snprintf(o->path, sizeof o->path, "%s", path); o->ver = 0; }
    if (!r || r->state != RS_READY || !r->blob || r->ver == o->ver) return o;
    o->ver = r->ver;
    tr_options_clear(o);
    yyjson_doc *d = yyjson_read(r->blob, strlen(r->blob), 0);
    size_t i, n, j, m;
    yyjson_val *opt, *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, opt) {
        const char *cat = yyjson_get_str(yyjson_obj_get(opt, "category"));
        if (!cat || strcmp(cat, category)) continue;
        yyjson_arr_foreach(yyjson_obj_get(opt, "options"), j, m, x) {
            const char *v = yyjson_get_str(yyjson_obj_get(x, "value")), *nm = yyjson_get_str(yyjson_obj_get(x, "name"));
            if (!v || o->n == TR_CHOICES) continue;
            o->value[o->n] = yb_strdup(v);
            o->name[o->n] = yb_strdup(nm ? nm : v);
            o->n++;
        }
        break;
    }
    yyjson_doc_free(d);
    return o;
}

/* api-client.md AP8: an endpoint asked directly, "api:<id>": the direct list's, else a profile that can be (its "direct") */
static const ui_agent *tr_direct(const char *spec) {
    if (!spec || strncmp(spec, "api:", 4)) return NULL;
    for (int i = 0; i < M.ndirect; i++) if (!strcmp(M.direct[i].id, spec + 4)) return &M.direct[i];
    const ui_agent *a = model_agent(spec + 4);
    return a && a->direct ? a : NULL;
}

/* its host, for the menu (where the text goes: AP10) */
static void url_host(const char *url, char *out, size_t cap) {
    const char *h = url ? strstr(url, "://") : NULL;
    h = h ? h + 3 : url ? url : "";
    size_t n = *h == '[' ? strcspn(h, "]") + (strchr(h, ']') ? 1 : 0) : strcspn(h, "/:?#");   /* ("[::1]": the brackets with it) */
    yb_snprintf(out, cap, "%.*s", (int)(n < cap ? n : cap - 1), h);
}

/* a direct one's models (its own list) as the model row's choices */
static const tr_options *tr_direct_models(const ui_agent *a) {
    tr_options *o = &tr_opt[0];
    char path[256];
    yb_snprintf(path, sizeof path, "api:%s|%d", a->id, a->nmodels);
    if (!strcmp(o->path, path)) return o;
    tr_options_clear(o);
    yb_snprintf(o->path, sizeof o->path, "%s", path);
    yyjson_doc *d = a->models ? yyjson_read(a->models, strlen(a->models), 0) : NULL;
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) {
        const char *v = yyjson_get_str(yyjson_obj_get(x, "value")), *nm = yyjson_get_str(yyjson_obj_get(x, "name"));
        if (!v || o->n == TR_CHOICES) continue;
        o->value[o->n] = yb_strdup(v);
        o->name[o->n] = yb_strdup(nm ? nm : v);
        o->n++;
    }
    yyjson_doc_free(d);
    return o;
}

/* one direct choice in the agent menu: its name, its host at the right, greyed out when refused or unavailable */
static void tr_direct_item(cui_ctx *ui, const ui_agent *x, const char *cur, int key) {
    char spec[160], host[96], right[200];
    yb_snprintf(spec, sizeof spec, "api:%s", x->id);
    url_host(x->url, host, sizeof host);
    bool refused = x->direct == YC_DIRECT_REFUSED + 1, testing = x->direct == YC_DIRECT_TESTING + 1;
    if (refused) TRF(right, sizeof right, settings_tr_direct_refused, TS("host", host));
    else if (testing) TRF(right, sizeof right, settings_tr_direct_testing, TS("host", host));
    else yb_snprintf(right, sizeof right, "%s", host);
    cui_push_id_int(ui, key);
    if (kit_menu_item(ui, x->name ? x->name : x->id, .checked = !strcmp(spec, cur), .disabled = !x->available || refused, .brand = x->brand ? x->brand : x->id,
                      .shortcut = right) && strcmp(spec, cur)) {
        ui_pref_set_text(PREF_TEXT_TR_AGENT, spec); ui_pref_set_text(PREF_TEXT_TR_MODEL, NULL); ui_pref_set_text(PREF_TEXT_TR_EFFORT, NULL);
    }
    cui_pop_id(ui);
}

/* which three a row is of: its agent's setting, the model's and the level's after it */
static int tr_group(int k) { return k >= PREF_TEXT_ER_AGENT && k <= PREF_TEXT_ER_EFFORT ? PREF_TEXT_ER_AGENT : PREF_TEXT_TR_AGENT; }
static void tr_set_agent(int group, const char *id) {   /* its model and level were the other's */
    ui_pref_set_text(group, id);
    ui_pref_set_text(group + 1, NULL);
    ui_pref_set_text(group + 2, NULL);
}

static bool tr_agent_ok(const ui_agent *a) {
    return a && a->driver && (!strcmp(a->driver, "claude") || !strcmp(a->driver, "codex")) && !a->disabled;
}

/* the languages offered besides the interface's (tags; their names as their speakers write them) */
static const struct { const char *tag, *name; } TR_LANGS[] = {
    { "zh-CN", "简体中文" }, { "zh-TW", "繁體中文" }, { "en-US", "English" }, { "ja", "日本語" }, { "ko", "한국어" },
    { "fr", "Français" }, { "de", "Deutsch" }, { "es", "Español" }, { "pt", "Português" }, { "it", "Italiano" },
    { "ru", "Русский" }, { "vi", "Tiếng Việt" },
};

static void tr_row(cui_ctx *ui, const row_def *r) {
    int k = r->pref;
    const int group = tr_group(k);
    const bool errands = group == PREF_TEXT_ER_AGENT;
    const char *cur = ui_pref_text(k), *agent = ui_pref_text(group);
    char id[32], label[300];
    yb_snprintf(id, sizeof id, "set-tr-%d", k);
    kit_setting_begin_ex(ui, id, yc_tr(r->label), &(kit_setting_opts){ .description = r->desc >= 0 ? yc_tr(r->desc) : NULL, .reset = cur[0] != 0 });
    cui_box(ui, .width = CUI_PX(FONT_FIELD_W)) {
        if (k == group) {
            const ui_agent *dx = tr_direct(cur);
            const ui_agent *a = dx ? dx : cur[0] ? model_agent(cur) : NULL;
            if (dx) TRF(label, sizeof label, settings_tr_direct_name, TS("name", dx->name ? dx->name : dx->id));
            else yb_snprintf(label, sizeof label, "%s", cur[0] ? (a && a->name ? a->name : cur) : TR(settings_tr_auto_agent));
            kit_select_field(ui, errands ? "er-agent" : "tr-agent", label) {
                if (kit_menu_item(ui, TR(settings_tr_auto_agent), .checked = !cur[0])) tr_set_agent(group, NULL);
                for (int i = 0; i < M.nagents; i++) {
                    const ui_agent *x = &M.agents[i];
                    if (!tr_agent_ok(x)) continue;
                    cui_push_id_int(ui, i);
                    if (kit_menu_item(ui, x->name ? x->name : x->id, .checked = !strcmp(x->id, cur), .disabled = !x->available, .brand = x->id,
                                      .shortcut = x->available ? NULL : TR(settings_tr_unavailable)) && strcmp(x->id, cur)) tr_set_agent(group, x->id);
                    cui_pop_id(ui);
                }
                /* AP8: endpoints asked directly (a provider profile's, the direct list's): no CLI started */
                bool any = !errands && M.ndirect > 0;
                for (int i = 0; i < M.nagents && !any && !errands; i++) any = M.agents[i].direct && !M.agents[i].disabled;
                if (any) {
                    kit_menu_separator(ui);
                    kit_menu_label(ui, TR(settings_tr_direct_group));
                    for (int i = 0; i < M.nagents; i++) if (M.agents[i].direct && !M.agents[i].disabled) tr_direct_item(ui, &M.agents[i], cur, 1000 + i);
                    for (int i = 0; i < M.ndirect; i++) if (!M.direct[i].disabled) tr_direct_item(ui, &M.direct[i], cur, 2000 + i);
                }
            }
        } else if (k == group + 1 || k == group + 2) {
            bool model = k == group + 1;
            const tr_options *o = NULL;
            const ui_agent *dx = tr_direct(agent);
            if (dx) { if (model) o = tr_direct_models(dx); }   /* (asked directly: its own models; no level, reasoning off) */
            else if (agent[0]) {   /* the agent's models; a model's levels (its own, once one is chosen) */
                char path[256];
                const char *m = ui_pref_text(group + 1);
                yb_snprintf(path, sizeof path, "%s%s%s", agent, !model && m[0] ? "\t" : "", !model && m[0] ? m : "");
                o = tr_choices((model ? 0 : 1) + (errands ? 2 : 0), path, model ? "model" : "thought_level");
            }
            const char *shown = NULL;
            for (int i = 0; o && cur[0] && i < o->n; i++) if (!strcmp(o->value[i], cur)) shown = o->name[i];
            const char *dflt = model ? TR(settings_tr_cheapest) : TR(settings_tr_lowest);
            yb_snprintf(label, sizeof label, "%s", cur[0] ? (shown ? shown : cur) : dflt);
            kit_select_field(ui, model ? (errands ? "er-model" : "tr-model") : errands ? "er-effort" : "tr-effort", label) {
                if (kit_menu_item(ui, dflt, .checked = !cur[0])) ui_pref_set_text(k, NULL);
                if (!agent[0]) kit_menu_item(ui, TR(settings_tr_pick_agent), .disabled = true);
                for (int i = 0; o && i < o->n; i++) {
                    cui_push_id_int(ui, i);
                    if (kit_menu_item(ui, o->name[i], .checked = !strcmp(o->value[i], cur))) {
                        ui_pref_set_text(k, o->value[i]);
                        if (model) ui_pref_set_text(group + 2, NULL);   /* (a level of another model's) */
                    }
                    cui_pop_id(ui);
                }
            }
        } else {   /* a language: the replies' ("" the interface's), or the one the person's messages are sent in ("" English) */
            bool send = k == PREF_TEXT_TR_SEND_LANG;
            const char *want = cur[0] ? cur : send ? "en-US" : NULL;   /* (the core's default "en": the same) */
            const char *shown = NULL;
            for (size_t i = 0; i < sizeof TR_LANGS / sizeof TR_LANGS[0]; i++) if (want && !strcmp(TR_LANGS[i].tag, want)) shown = TR_LANGS[i].name;
            if (want) yb_snprintf(label, sizeof label, "%s", shown ? shown : want);
            else TRF(label, sizeof label, settings_tr_lang_ui, TS("name", yc_tr_native_name(yc_tr_locale())));
            kit_select_field(ui, send ? "tr-send-lang" : "tr-lang", label) {
                if (!send) {
                    char auto_label[160];
                    TRF(auto_label, sizeof auto_label, settings_tr_lang_ui, TS("name", yc_tr_native_name(yc_tr_locale())));
                    if (kit_menu_item(ui, auto_label, .checked = !cur[0])) ui_pref_set_text(k, NULL);
                }
                for (size_t i = 0; i < sizeof TR_LANGS / sizeof TR_LANGS[0]; i++) {
                    cui_push_id_int(ui, (int)i);
                    if (kit_menu_item(ui, TR_LANGS[i].name, .checked = want && !strcmp(TR_LANGS[i].tag, want)))
                        ui_pref_set_text(k, send && !strcmp(TR_LANGS[i].tag, "en-US") ? NULL : TR_LANGS[i].tag);   /* (English: the default) */
                    cui_pop_id(ui);
                }
            }
        }
    }
    if (kit_setting_end(ui)) {
        ui_pref_set_text(k, NULL);
        if (k == group) { ui_pref_set_text(group + 1, NULL); ui_pref_set_text(group + 2, NULL); }
    }
}

/* a row for another layout than the one in use (batch 14: each layout's Dock setting shows with it alone; C has none) */
static bool row_hidden(int i) {
    int p = ROWS[i].pref;
    return (p == PREF_DOCK_IDE && ui_pref(PREF_LAYOUT) != LAYOUT_IDE) || (p == PREF_DOCK_BENCH && ui_pref(PREF_LAYOUT) != LAYOUT_BENCH)
        || (ROWS[i].control == CTL_TRANSLATE && p == PREF_TEXT_TR_EFFORT && !strncmp(ui_pref_text(PREF_TEXT_TR_AGENT), "api:", 4))   /* (asked directly: reasoning off, no level) */
        || ((p == PREF_DOCK_TILES || p == PREF_DOCK_AT || p == PREF_DOCK_SPACES) && ui_lay()->dock == UI_DOCK_NEVER)   /* (a layout with no Dock: nothing to look at) */
        || (p == PREF_DOCK_SPACES && !ui_spaces_on())   /* (no space made: nothing of them shows) */
        || (p == PREF_DOCK_AT && !ui_dock_may_be_bottom());   /* (only the rail: no handle to place) */   /* (a layout with no Dock: nothing to look at) */
}

/* the table's rows of `page`, a section for each run of one section title */
static void table_rows(cui_ctx *ui, int page) {
    int section = -1;
    bool open = false;
    for (int i = 0; i < NROWS; i++) {
        if (ROWS[i].page != page || row_hidden(i)) continue;
        if (ROWS[i].section != section) {
            if (open) { kit_section_end(ui); cui_gap(ui, GROUP_GAP); }
            section = ROWS[i].section;
            kit_section_begin(ui, yc_tr(section));
            open = true;
        }
        build_row(ui, i);
    }
    if (open) { kit_section_end(ui); cui_gap(ui, GROUP_GAP); }
}

/* ---- the pages that are more than rows ---- */

/* the command that logs an account in, in its own folder; false for others */
static bool login_command(const ui_agent *a, char *out, size_t cap) {
    if (!a->login_cmd) return false;
    yb_snprintf(out, cap, "%s", a->login_cmd);
    return true;
}

/* "Add an account" (research/ycode-多账号与多供应商设计.html 2): Claude Code or Codex, a name, a folder; the core
 * writes it into agents.json and links the folder's sessions to the CLI's default ones (core/agent/accounts.c) */
static struct { bool open, instructions; int cli, how; char name[64], folder[256], key[300]; } ACC;

#define ACC_PENDING 60.0   /* seconds an account just added is waited for (one whose CLI is checked first: isocheck.c) */
/* an account just added, logged in once it is in the catalog (its login started on its row: views/providerview.c) */
static struct { char name[64], base[96]; char how[32], key[300]; double until; } PENDING;
static const char *const HOW[2][3] = { { "claudeai", "console", "sso" }, { "chatgpt", "chatgptDeviceCode", "apiKey" } };

/* self test: an account added as the dialog adds it, of any base (a mock's), logged in once listed */
void ui_account_test_add(cui_ctx *ui, const char *base, const char *name, const char *folder, const char *how) {
    ui_agent_account_add(base, name, folder, false);   /* (its row offers the global instructions) */
    yb_snprintf(PENDING.name, sizeof PENDING.name, "%s", name);
    yb_snprintf(PENDING.base, sizeof PENDING.base, "%s", base);
    yb_snprintf(PENDING.how, sizeof PENDING.how, "%s", how);
    PENDING.key[0] = 0;
    PENDING.until = cui_time(ui) + ACC_PENDING;
}

/* the account added a moment ago, once the catalog has it: its login started (the key, if any, handed over and dropped) */
void ui_account_pending_login(double now) {
    if (!PENDING.name[0]) return;
    if (now > PENDING.until) { memset(&PENDING, 0, sizeof PENDING); return; }
    for (int i = 0; i < M.nagents; i++) {
        const ui_agent *a = &M.agents[i];
        if (!a->user || !a->home || !a->name || strcmp(a->name, PENDING.name) || !a->base || strcmp(a->base, PENDING.base)) continue;
        ui_agent_auth(a->id, 1, PENDING.how, PENDING.key[0] ? PENDING.key : NULL);
        memset(&PENDING, 0, sizeof PENDING);
        return;
    }
}

static void account_folder_default(void) {   /* ~/.claude-<name>: lower case, a dash for a space */
    yb_snprintf(ACC.folder, sizeof ACC.folder, "~/.%s-%s", UI_ACCOUNT_CLI[ACC.cli].folder, ACC.name[0] ? ACC.name : "2");
    for (char *c = ACC.folder; *c; c++) *c = *c == ' ' ? '-' : (char)tolower((unsigned char)*c);
}

static void copy_button(cui_ctx *ui, const char *text) {   /* a command to copy */
    if (kit_icon_button(ui, CUI_ICON_COPY, TR(settings_agent_copy_login))) cui_set_clipboard_text(ui, text);
}

void ui_settings_test_account(bool open) {   /* self test: the dialog as "Add Account…" opens it */
    ACC.open = ACC.instructions = open;
    yb_snprintf(ACC.name, sizeof ACC.name, "Work");
    account_folder_default();
}

static void account_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(settings_account_title), &ACC.open, .width = 480, .description = TR(settings_account_desc)) {
        const char *names[UI_ACCOUNT_CLIS];
        int which[UI_ACCOUNT_CLIS], nc = 0, at = 0;
        for (int c = 0; c < UI_ACCOUNT_CLIS; c++) {
            if (!ui_account_cli_shown(c)) continue;
            const ui_agent *b = model_agent(UI_ACCOUNT_CLI[c].agent);
            if (c == ACC.cli) at = nc;
            which[nc] = c;
            names[nc++] = b ? b->name : UI_ACCOUNT_CLI[c].name;
        }
        if (kit_segmented(ui, "account-cli", names, nc, &at)) { ACC.cli = which[at]; account_folder_default(); ACC.how = 0; }
        int f = 0, g = 0;
        cui_column(ui, .width = CUI_FILL, .gap = 4) {   /* each label with its field */
            kit_text(ui, TR(settings_account_name), .small = true, .tone = KIT_TONE_DIM);
            char was[64];
            yb_snprintf(was, sizeof was, "%s", ACC.name);
            f = kit_input(ui, "account-name", ACC.name, sizeof ACC.name, .framed = true, .autofocus = true);
            if (strcmp(was, ACC.name)) account_folder_default();   /* the folder follows the name until it is typed in */
        }
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            kit_text(ui, TR(settings_account_folder), .small = true, .tone = KIT_TONE_DIM);
            g = kit_input(ui, "account-folder", ACC.folder, sizeof ACC.folder, .framed = true);
        }
        /* how it logs in (the CLI's own ways: core/agent/login.c), started as soon as it is added */
        if (ACC.cli < 2) cui_column(ui, .width = CUI_FILL, .gap = 4) {
            kit_text(ui, TR(settings_account_how), .small = true, .tone = KIT_TONE_DIM);
            const char *hows[2][3] = { { TR(settings_account_how_claudeai), TR(settings_account_how_console), TR(settings_account_how_sso) },
                                       { TR(settings_account_how_chatgpt), TR(settings_account_how_device), TR(settings_account_how_apikey) } };
            kit_segmented(ui, "account-how", hows[ACC.cli], 3, &ACC.how);
        }
        if (!ACC.cli) kit_checkbox(ui, "account-instructions", TR(settings_account_instructions), &ACC.instructions);
        bool by_key = ACC.cli == 1 && ACC.how == 2;
        if (by_key) kit_input(ui, "account-key", ACC.key, sizeof ACC.key, .framed = true, .password = true, .placeholder = TR(accounts_apikey));
        kit_text(ui, by_key ? TR(settings_account_after_key) : ACC.cli < 2 ? TR(settings_account_after) : TR(settings_account_after_here), .small = true, .tone = KIT_TONE_DIM);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "account-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) ACC.open = false;
            bool ok = ACC.name[0] && ACC.folder[0] && (!by_key || ACC.key[0]);
            if ((kit_button(ui, "account-add", TR(settings_account_add), KIT_BUTTON_PRIMARY, ok) || ((f | g) & CUI_SUBMITTED)) && ok) {
                ui_agent_account_add(UI_ACCOUNT_CLI[ACC.cli].agent, ACC.name, ACC.folder, !ACC.cli && ACC.instructions);
                yb_snprintf(PENDING.name, sizeof PENDING.name, "%s", ACC.name);   /* logged in when the catalog has it */
                yb_snprintf(PENDING.base, sizeof PENDING.base, "%s", UI_ACCOUNT_CLI[ACC.cli].agent);
                yb_snprintf(PENDING.how, sizeof PENDING.how, "%s", ACC.cli < 2 ? HOW[ACC.cli][ACC.how] : "");
                yb_snprintf(PENDING.key, sizeof PENDING.key, "%s", by_key ? ACC.key : "");
                PENDING.until = cui_time(ui) + ACC_PENDING;
                ACC.open = false;
            }
        }
    }
    if (!ACC.open) memset(ACC.key, 0, sizeof ACC.key);   /* not kept in the window */
    ui_account_pending_login(cui_time(ui));
}

/* ---- an agent's settings: a built-in's switch, arguments added after its own and variables (agents.json's override);
 * a custom agent's name, command and protocol as well (accounts.c yc_agent_entry_save): an ACP CLI, or Claude Code or
 * Codex at a path of their own (another version, one not on PATH) on their own drivers ---- */

#define AGENT_ICON_W 28   /* kit_icon_button's width (CUI_SIZE_SM): a native row's empty settings column */

static struct { bool open, builtin, enabled; int proto; char id[96], name[64], command[256], args[512]; kit_pair_list env; bool env_wrong; } AG;

/* the protocols a custom agent can speak (yc_agent's driver), what its command and arguments look like */
static const char *const PROTO_DRIVER[] = { "acp", "claude", "codex" };
static const char *const PROTO_CMD[] = { "kimi", "~/bin/claude", "/opt/codex/bin/codex" };
static const char *const PROTO_ARGS_HINT[] = { "acp", "", "app-server" };
static const char *const PROTO_ARGS[] = { "", "", "app-server" };   /* filled in: Codex's driver talks to its app-server */

static int proto_of(const char *driver) {
    for (int i = 0; i < 3; i++) if (driver && !strcmp(driver, PROTO_DRIVER[i])) return i;
    return 0;
}

/* what each one can be given (their own documentation's variables): a hint in the empty field */
static const struct { const char *id, *env; } AGENT_HINTS[] = {
    { "antigravity", "GEMINI_API_KEY=${GEMINI_API_KEY}" },
    { "omp", "OPENAI_API_KEY=${OPENAI_API_KEY}" },
    { "opencode", "OPENCODE_CONFIG=~/.config/opencode/opencode.json" },
    { "cursor", "CURSOR_API_KEY=${CURSOR_API_KEY}" },
    { "copilot", "GH_TOKEN=${GH_TOKEN}" },
    { "qwen", "OPENAI_API_KEY=${OPENAI_API_KEY}\nOPENAI_BASE_URL=https://…\nOPENAI_MODEL=qwen3-coder-plus" },
    { "goose", "GOOSE_PROVIDER=anthropic\nGOOSE_MODEL=claude-sonnet-4-5" },
};

static const char *env_hint(const char *id) {
    for (size_t i = 0; i < sizeof AGENT_HINTS / sizeof AGENT_HINTS[0]; i++) if (!strcmp(AGENT_HINTS[i].id, id)) return AGENT_HINTS[i].env;
    return "NAME=value\nAPI_KEY=${API_KEY}";
}

/* a value is hidden (dots, an eye): a key's, by its name, unless it is only where to take it from (kit_pairs' .secret) */
bool ui_pair_secret(const char *name, const char *value) { return yc_env_name_secret(name, strlen(name)) && value[0] != '$'; }

static void env_of(const ui_agent *a, kit_pair_list *out) {
    for (int i = 0; i < a->nenv; i++) {
        if (a->env[i].kept) kit_pairs_add_kept(out, a->env[i].name, a->env[i].value);
        else kit_pairs_add(out, a->env[i].name, a->env[i].value);
    }
}

static void agent_edit(const ui_agent *a) {   /* NULL: a new one (ACP until another protocol is picked) */
    kit_pairs_clear(&AG.env);
    memset(&AG, 0, sizeof AG);
    AG.open = true;
    AG.enabled = !a || !a->disabled;
    if (!a) return;
    AG.builtin = a->builtin;
    AG.proto = proto_of(a->driver);
    yb_snprintf(AG.id, sizeof AG.id, "%s", a->id);
    yb_snprintf(AG.name, sizeof AG.name, "%s", a->name);
    yb_snprintf(AG.command, sizeof AG.command, "%s", a->cmd ? a->cmd : "");
    yb_snprintf(AG.args, sizeof AG.args, "%s", a->args_text ? a->args_text : "");
    env_of(a, &AG.env);
}

/* the dialog's fields (or a row's: its switch flipped) to agents.json: arguments split at spaces ("…" keeps one),
 * variables by name (a kept one as the hint it came with: the core has its value) */
static void agent_send(const char *id, bool builtin, bool enabled, const char *name, const char *command, const char *driver,
                       const char *args, const kit_pair_list *env) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    if (id && *id) yyjson_mut_obj_add_strcpy(d, o, "id", id);
    if (!builtin) {
        yyjson_mut_obj_add_strcpy(d, o, "name", name);
        yyjson_mut_obj_add_strcpy(d, o, "command", command);
        yyjson_mut_obj_add_strcpy(d, o, "driver", driver && *driver ? driver : "acp");
    }
    yyjson_mut_obj_add_bool(d, o, "enabled", enabled);
    yyjson_mut_val *av = yyjson_mut_arr(d);
    for (const char *c = args ? args : ""; *c; ) {
        while (*c == ' ' || *c == '\t' || *c == '\n') c++;
        if (!*c) break;
        char one[512];
        size_t n = 0;
        bool quoted = *c == '"';
        if (quoted) c++;
        while (*c && (quoted ? *c != '"' : (*c != ' ' && *c != '\t' && *c != '\n')) && n < sizeof one - 1) one[n++] = *c++;
        if (quoted && *c == '"') c++;
        one[n] = 0;
        if (n) yyjson_mut_arr_add_strcpy(d, av, one);
    }
    yyjson_mut_obj_add_val(d, o, "args", av);
    yyjson_mut_val *ev = yyjson_mut_obj(d);
    for (int i = 0; env && i < env->n; i++) {
        const kit_pair *p = env->v[i];
        if (p->name[0]) yyjson_mut_obj_add(ev, yyjson_mut_strcpy(d, p->name), yyjson_mut_strcpy(d, kit_pair_kept(p) ? p->hint : p->value));
    }
    yyjson_mut_obj_add_val(d, o, "env", ev);
    yyjson_mut_doc_set_root(d, o);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (json) ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, json, NULL, 3, 0);
    free(json);
}

/* the agent's program chosen (ui_pick) into the field */
static void agent_command_picked(const char *path, int64_t a, int64_t b) { (void)a; (void)b; yb_snprintf(AG.command, sizeof AG.command, "%s", path); }

static bool pairs_any(const kit_pair_list *l) { for (int i = 0; i < l->n; i++) if (!kit_pair_blank(l->v[i])) return true; return false; }

static void agent_dialog(cui_ctx *ui) {
    if (!AG.open) return;
    const char *title = !AG.id[0] ? TR(settings_agent_add_title) : AG.name;
    kit_dialog(ui, title, &AG.open, .width = 520, .description = !AG.id[0] ? TR(settings_agent_add_desc) : AG.builtin ? TR(settings_agent_edit_builtin) : TR(settings_agent_edit_custom)) {
        int f = 0;
        if (!AG.builtin) {
            cui_column(ui, .width = CUI_FILL, .gap = 4) {
                kit_text(ui, TR(settings_account_name), .small = true, .tone = KIT_TONE_DIM);
                f |= kit_input(ui, "agent-name", AG.name, sizeof AG.name, .framed = true, .autofocus = !AG.id[0], .placeholder = "Kimi CLI");
            }
            cui_column(ui, .width = CUI_FILL, .gap = 4) {
                kit_text(ui, TR(settings_agent_protocol), .small = true, .tone = KIT_TONE_DIM);
                const char *protos[] = { TR(settings_agent_proto_acp), TR(settings_agent_proto_claude), TR(settings_agent_proto_codex) };
                int was = AG.proto;
                if (kit_segmented(ui, "agent-proto", protos, 3, &AG.proto) && AG.proto != was && !strcmp(AG.args, PROTO_ARGS[was]))
                    yb_snprintf(AG.args, sizeof AG.args, "%s", PROTO_ARGS[AG.proto]);   /* the arguments it needs, unless changed */
            }
            cui_column(ui, .width = CUI_FILL, .gap = 4) {
                kit_text(ui, TR(settings_agent_command), .small = true, .tone = KIT_TONE_DIM);
                cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
                    f |= kit_input(ui, "agent-command", AG.command, sizeof AG.command, .framed = true, .placeholder = PROTO_CMD[AG.proto]);
                    if (kit_button(ui, "agent-browse", TR(settings_agent_browse), KIT_BUTTON_NEUTRAL, true)) {
                        ui_pick(&(ui_pick_opts){ .kind = UI_PICK_OPEN, .title = TR(settings_agent_command) }, agent_command_picked);
                    }
                }
                kit_text(ui, TR(settings_agent_command_desc), .small = true, .tone = KIT_TONE_DIM);
            }
        } else {
            cui_column(ui, .width = CUI_FILL, .gap = 4) {
                kit_text(ui, TR(settings_agent_command), .small = true, .tone = KIT_TONE_DIM);
                const ui_agent *a = model_agent(AG.id);
                kit_text(ui, a && a->detail ? a->detail : AG.command, .mono = true, .nowrap = true);
            }
        }
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            kit_text(ui, AG.builtin ? TR(settings_agent_args_more) : TR(settings_agent_args), .small = true, .tone = KIT_TONE_DIM);
            f |= kit_input(ui, "agent-args", AG.args, sizeof AG.args, .framed = true, .placeholder = AG.builtin ? "--model …" : PROTO_ARGS_HINT[AG.proto]);
        }
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            kit_text(ui, TR(settings_agent_env), .small = true, .tone = KIT_TONE_DIM);
            kit_pairs(ui, "agent-env", &AG.env, .hints = env_hint(AG.id), .valid = yc_env_name_ok, .secret = ui_pair_secret, .most = YC_AGENT_ENV, .wrong = &AG.env_wrong);
            kit_text(ui, TR(settings_agent_env_desc), .small = true, .tone = KIT_TONE_DIM);
        }
        kit_dialog_footer(ui) {
            if (AG.builtin && kit_button(ui, "agent-reset", TR(settings_agent_reset), KIT_BUTTON_GHOST, AG.args[0] || pairs_any(&AG.env))) { AG.args[0] = 0; kit_pairs_clear(&AG.env); }
            cui_spacer(ui);
            if (kit_button(ui, "agent-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) AG.open = false;
            bool ok = (AG.builtin || (AG.name[0] && AG.command[0])) && !AG.env_wrong;
            if ((kit_button(ui, "agent-save", TR(provider_save), KIT_BUTTON_PRIMARY, ok) || (f & CUI_SUBMITTED)) && ok) {
                agent_send(AG.id, AG.builtin, AG.enabled, AG.name, AG.command, PROTO_DRIVER[AG.proto], AG.args, &AG.env);
                AG.open = false;
            }
        }
    }
    if (!AG.open) kit_pairs_clear(&AG.env);
}

static void agent_flip(const ui_agent *a) {   /* its switch: the rest as it is */
    kit_pair_list env = { 0 };
    env_of(a, &env);
    agent_send(a->id, a->builtin, a->disabled, a->name, a->cmd, a->driver, a->args_text, &env);
    kit_pairs_clear(&env);
}

void ui_agent_test_edit(const char *id) { agent_edit(id ? model_agent(id) : NULL); }
void ui_agent_test_new(const char *name, const char *command, const char *driver, const char *args) {
    agent_send(NULL, false, true, name, command, driver, args, NULL);
}
void ui_agent_test_switch(const char *id) {
    const ui_agent *a = model_agent(id);
    if (a) agent_flip(a);
}

/* one of the catalog's rows: its name, what it is, copy its login, its settings, remove it (a custom one), whether it
 * can run, its switch */
static void agent_row(cui_ctx *ui, int i) {
    const ui_agent *a = &M.agents[i];
    char desc[400];
    yb_snprintf(desc, sizeof desc, "%s", a->detail ? a->detail : "");
    cui_push_id_int(ui, i);
    kit_setting_begin_ex(ui, "agent", a->name, &(kit_setting_opts){ .description = desc });
    char login[400];
    if (!a->disabled && login_command(a, login, sizeof login)) copy_button(ui, login);
    bool native = a->builtin && a->driver && (!strcmp(a->driver, "claude") || !strcmp(a->driver, "codex"));   /* (one you added on their protocol: its own settings) */
    if (a->user && !a->builtin) {
        if (kit_icon_button(ui, CUI_ICON_TRASH_2, TR(settings_agent_delete))) cui_popover_open(ui, "agent-ask");
        if (kit_confirm(ui, "agent-ask", .title = TRS(settings_agent_remove_title, TS("name", a->name)), .description = TR(settings_agent_delete_desc), .action = TR(settings_agent_delete)))
            ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, a->id, NULL, 0, 0);
    }
    const char *state = a->disabled ? TR(settings_agent_off) : a->available ? TR(settings_agent_available)
                      : a->missing ? TRS(settings_agent_needs, TS("name", a->missing)) : TR(settings_agent_missing);
    kit_text(ui, state, .small = true, .tone = !a->disabled && a->available ? KIT_TONE_ADDED : KIT_TONE_DIM, .nowrap = true);
    /* the settings in a column of their own (the same place on every row; the native ones have theirs on the Accounts page) */
    if (native) cui_box(ui, .width = CUI_PX(AGENT_ICON_W), .height = CUI_PX(1)) {}
    else if (kit_icon_button(ui, CUI_ICON_SLIDERS_HORIZONTAL, TR(settings_agent_settings))) agent_edit(a);
    if (kit_switch(ui, "agent-on", !a->disabled)) agent_flip(a);
    kit_setting_end(ui);
    cui_pop_id(ui);
}

/* the CLIs ycode knows, each once (accounts and providers have a page of their own: providerview.c), and the ACP
 * agents a person added */
static void agents_page(cui_ctx *ui) {
    kit_section(ui, TR(settings_group_agents)) {
        if (!M.nagents)
            kit_setting_begin_ex(ui, "agents-none", TR(settings_agents_none), &(kit_setting_opts){ 0 }), kit_setting_end(ui);
        for (int i = 0; i < M.nagents; i++) if (!M.agents[i].home && !M.agents[i].url && !M.agents[i].base && (M.agents[i].builtin || !M.agents[i].user)) agent_row(ui, i);
    }
    bool custom = false;
    for (int i = 0; i < M.nagents; i++) if (M.agents[i].user && !M.agents[i].builtin && !M.agents[i].base && !M.agents[i].url) custom = true;
    if (custom) kit_section(ui, TR(settings_group_custom_agents)) {
        for (int i = 0; i < M.nagents; i++) if (M.agents[i].user && !M.agents[i].builtin && !M.agents[i].base && !M.agents[i].url) agent_row(ui, i);
    }
    cui_gap(ui, 8);
    cui_row(ui, .width = CUI_FILL, .gap = 8) {
        if (kit_button(ui, "agents-add-acp", TR(settings_agent_add), KIT_BUTTON_NEUTRAL, true)) agent_edit(NULL);
        if (kit_button(ui, "agents-scan", TR(settings_agents_scan), KIT_BUTTON_GHOST, true)) ui_cmd(CMD_REFRESH_AGENTS, 0, 0, NULL, NULL, 0, 0);
    }
    cui_gap(ui, 6);
    kit_text(ui, TR(settings_agents_native_note), .small = true, .tone = KIT_TONE_DIM);
    agent_dialog(ui);
}

/* "Add an account" for the CLI (0 Claude Code, 1 Codex): opened from its card on the Accounts page */
void ui_account_open(int cli) {
    ACC.open = ACC.instructions = true;
    ACC.cli = cli;
    ACC.name[0] = 0;
    account_folder_default();
}

/* the Accounts page (views/providerview.c) and its two dialogs */
static void accounts_page(cui_ctx *ui) {
    ui_accounts_page(ui);
    account_dialog(ui);
    ui_provider_dialog(ui);
}

static bool has_query(const char *text, const char *q);

/* F4: each command's binding (keys.c), recorded again by a click on "Change" and the keys pressed (Escape cancels,
 * Backspace leaves it with none), back to its default by "Reset" (the row's reset); two of one scope on one
 * combination both say so, in the warning's tone */
static int recording_k;   /* the row recording, UI_K_NONE none */
int ui_settings_test_conflicts(void) {   /* self test */
    int n = 0;
    for (int k = UI_K_NONE + 1; k < UI_K_COUNT; k++) n += ui_key_conflict(k) != UI_K_NONE;
    return n;
}

static void keys_page(cui_ctx *ui, const char *q) {
    bool any = false;
    if (recording_k) {
        cui_key_combo c;
        bool cancel;
        if (ui_key_capture(ui, &c, &cancel)) { ui_key_set(recording_k, c, false); recording_k = UI_K_NONE; }
        else if (cancel) recording_k = UI_K_NONE;
    }
    ui_keys_recording(recording_k != UI_K_NONE);
    for (int k = UI_K_NONE + 1; k < UI_K_COUNT; k++) {
        const char *name = ui_key_name(k), *keys = ui_keys(k);
        if (!name || (q && !has_query(name, q) && !(keys && has_query(keys, q)))) continue;
        if (!any) { kit_section_begin(ui, q ? TR(settings_page_keys) : TR(settings_group_keys)); any = true; }
        cui_push_id_int(ui, k);
        int other = ui_key_conflict(k);
        char also[200] = "";
        if (other) TRF(also, sizeof also, settings_key_conflict, TS("other", ui_key_name(other)));
        bool reset = kit_setting_begin_ex(ui, "key", name, &(kit_setting_opts){ .description = other ? also : NULL, .reset = ui_key_is_own(k) });
        (void)reset;
        cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
            if (recording_k == k) kit_text(ui, TR(settings_key_press), .small = true, .tone = KIT_TONE_ACCENT, .nowrap = true);
            else if (keys) kit_keycap(ui, keys);
            else kit_text(ui, TR(settings_key_none), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            if (other) kit_text(ui, "\xe2\x9a\xa0", .small = true, .tone = KIT_TONE_WARNING);
            if (kit_link(ui, "change", recording_k == k ? TR(common_cancel) : TR(settings_key_change)))
                recording_k = recording_k == k ? UI_K_NONE : k;
        }
        if (kit_setting_end(ui)) { ui_key_set(k, (cui_key_combo){ 0, CUI_KEY_NONE }, true); if (recording_k == k) recording_k = UI_K_NONE; }
        cui_pop_id(ui);
        V.rows_built++;
    }
    if (any) { kit_section_end(ui); cui_gap(ui, GROUP_GAP); }
    /* the mouse's fixed ones (not bound to keys, not changed here): shown so they are found */
    static const struct { int name, desc; } MOUSE_ROWS[] = { { TR_settings_mouse_sideways, TR_settings_mouse_sideways_desc } };
    char wheel[64];
#ifdef __APPLE__
    yb_snprintf(wheel, sizeof wheel, "\xe2\x87\xa7 %s", TR(settings_mouse_wheel));   /* (as a binding reads here: ⇧ first) */
#else
    yb_snprintf(wheel, sizeof wheel, "Shift+%s", TR(settings_mouse_wheel));
#endif
    any = false;
    for (int i = 0; i < (int)(sizeof MOUSE_ROWS / sizeof MOUSE_ROWS[0]); i++) {
        const char *name = yc_tr(MOUSE_ROWS[i].name);
        if (q && !has_query(name, q) && !has_query(wheel, q)) continue;
        if (!any) { kit_section_begin(ui, TR(settings_group_mouse)); any = true; }
        cui_push_id_int(ui, 1000 + i);
        kit_setting_begin_ex(ui, "mouse", name, &(kit_setting_opts){ .description = yc_tr(MOUSE_ROWS[i].desc) });
        kit_keycap(ui, wheel);
        kit_setting_end(ui);
        cui_pop_id(ui);
        V.rows_built++;
    }
    if (any) { kit_section_end(ui); cui_gap(ui, GROUP_GAP); }
}

static void paint_logo(cui_ctx *ui, cui_rect r, void *user) { (void)user; ui_icon_logo(ui, r.x, r.y, r.w); }

static void about_page(cui_ctx *ui) {
    cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6, .pad_top = 24, .pad_bottom = 24) {
        kit_painted(ui, "about-logo", CUI_PX(72), CUI_PX(72), paint_logo, NULL, 0);
        cui_box(ui, .height = CUI_PX(6)) {}
        kit_title(ui, "YCode");
        kit_text(ui, TR(settings_about_tagline), .tone = KIT_TONE_MUTED);
        if (kit_link(ui, "about-version", TRS(settings_version, TS("version", YCODE_VERSION_TEXT)))) {
            cui_set_clipboard_text(ui, YCODE_VERSION_TEXT);
            kit_toast(ui, TR(settings_version_copied), 0);
        }
        if (kit_link(ui, "about-whats-new", TR(whatsnew_title))) { ui_settings_close(); ui_whatsnew_open(); }   /* views/whatsnew.c */
    }
    ui_update_about(ui);   /* views/update.c: where the update is, and its button */
    static const char *const parts[][2] = {
        { "CUI", "MIT" }, { "libuv", "MIT" }, { "yyjson", "MIT" }, { "SQLite", "Public Domain" },
        { "libghostty-vt", "MIT" }, { "Wuffs", "Apache-2.0" }, { "Monocypher", "BSD-2-Clause" }, { "Winc", "Apache-2.0" },
    };
    kit_section(ui, TR(settings_group_built_with)) {
        for (int i = 0; i < (int)(sizeof parts / sizeof parts[0]); i++) {
            cui_push_id_int(ui, i);
            kit_setting_begin_ex(ui, "part", parts[i][0], &(kit_setting_opts){ 0 });
            kit_text(ui, parts[i][1], .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
            kit_setting_end(ui);
            cui_pop_id(ui);
        }
    }
}

/* ---- search ---- */

/* the query in the text, ignoring ASCII case */
static bool has_query(const char *text, const char *q) {
    size_t nq = strlen(q);
    for (const char *t = text; *t; t++) {
        size_t i = 0;
        while (i < nq && t[i] && tolower((unsigned char)t[i]) == tolower((unsigned char)q[i])) i++;
        if (i == nq) return true;
    }
    return false;
}

static bool row_matches(int i, const char *q) {
    const row_def *r = &ROWS[i];
    return has_query(yc_tr(r->label), q) || (r->desc >= 0 && has_query(yc_tr(r->desc), q)) || has_query(yc_tr(r->section), q) ||
           has_query(yc_tr(page_title(r->page)), q) || has_query(yc_tr(NAV[nav_of(r->page)].title), q);
}

/* "Agents › Usage": the entry's name, and the tab's or the page's when it is another */
static void page_path(int page, char *out, size_t cap) {
    int n = nav_of(page), title = NAV[n].tabs ? tab_title(page) : page_title(page);
    if (title == NAV[n].title) yb_snprintf(out, cap, "%s", yc_tr(title));
    else yb_snprintf(out, cap, "%s \xe2\x80\xba %s", yc_tr(NAV[n].title), yc_tr(title));
}

/* the pages and tabs whose name has the query, each with a link to it (most of what is on them is not rows of the
 * table: a merged page's name is how it is found) */
static bool page_results(cui_ctx *ui, const char *q) {
    bool open = false;
    for (int page = 0; page < SET_PAGES; page++) {
        int n = nav_of(page);
        if (!has_query(yc_tr(page_title(page)), q) && !has_query(yc_tr(tab_title(page)), q) && !has_query(yc_tr(NAV[n].title), q)) continue;
        if (!open) { kit_section_begin(ui, TR(settings_search_pages)); open = true; }
        char path[160];
        page_path(page, path, sizeof path);
        cui_push_id_int(ui, page);
        kit_setting_begin_ex(ui, "page-hit", path, &(kit_setting_opts){ 0 });
        if (kit_link(ui, "go", TR(settings_search_go))) { ui_settings_open(page); V.query[0] = 0; }
        kit_setting_end(ui);
        cui_pop_id(ui);
    }
    if (open) { kit_section_end(ui); cui_gap(ui, GROUP_GAP); }
    return open;
}

static void search_results(cui_ctx *ui, const char *q) {
    bool any = page_results(ui, q);
    for (int n = 0; n < NNAV; n++) {
        bool open = false;
        for (int k = 0; k < nav_pages(n); k++)
            for (int i = 0; i < NROWS; i++) {
                if (ROWS[i].page != NAV[n].pages[k] || !row_matches(i, q) || row_hidden(i)) continue;
                if (!open) { kit_section_begin(ui, yc_tr(NAV[n].title)); open = true; }
                build_row(ui, i);
            }
        if (open) { kit_section_end(ui); cui_gap(ui, GROUP_GAP); any = true; }
    }
    int before = V.rows_built;
    keys_page(ui, q);
    any |= V.rows_built > before;
    if (!any) kit_text(ui, TR(settings_search_empty), .tone = KIT_TONE_MUTED);
}

/* ---- the card ---- */

static void page_body(cui_ctx *ui, int page) {
    table_rows(ui, page);
    if (page == SET_PAGE_AGENTS) agents_page(ui);
    else if (page == SET_PAGE_ACCOUNTS) accounts_page(ui);
    else if (page == SET_PAGE_PERMISSIONS) ui_permissions_page(ui);
    else if (page == SET_PAGE_KEYS) keys_page(ui, NULL);
    else if (page == SET_PAGE_STORAGE) ui_storage_page(ui);
    else if (page == SET_PAGE_USAGE) ui_usage_page(ui);
    else if (page == SET_PAGE_ROLES) ui_roles_page(ui);
    else if (page == SET_PAGE_SKILLS) ui_skills_page(ui);
    else if (page == SET_PAGE_MCP) ui_mcp_page(ui);
    else if (page == SET_PAGE_ABOUT) about_page(ui);
    else if (page == SET_PAGE_REMOTE) ui_remote_page(ui);
    else if (page == SET_PAGE_ENVS) ui_envs_page(ui);
}

/* a page that fills the body itself: a list of its own that scrolls, with what stays above it */
static bool own_body(cui_ctx *ui, int page) {
    if (page == SET_PAGE_SERVERS) ui_servers_page(ui);
    else if (page == SET_PAGE_SRVLOG) ui_srvlog_page(ui);
    else return false;
    return true;
}

/* a tabbed entry's tabs, under the breadcrumb and outside the body's scroll (always seen) */
static void tabs(cui_ctx *ui, int n) {
    const char *labels[NAV_MAX_PAGES];
    int np = nav_pages(n), at = 0;
    for (int k = 0; k < np; k++) {
        labels[k] = yc_tr(tab_title(NAV[n].pages[k]));
        if (NAV[n].pages[k] == V.page) at = k;
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = BODY_PAD, .pad_right = BODY_PAD, .pad_bottom = 12) {
        cui_push_id_int(ui, n);
        if (kit_segmented(ui, "settings-tabs", labels, np, &at)) { V.page = NAV[n].pages[at]; V.tab[n] = V.page; }
        cui_pop_id(ui);
    }
}

static void nav(cui_ctx *ui, bool searching) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(HEADER_H), .align = CUI_ALIGN_CENTER) {
        bool focused = false;
        kit_search_field(ui, "settings-search", V.query, sizeof V.query, TR(settings_search_placeholder), V.focus_search, &focused);
        V.focus_search = false;
    }
    int cur = nav_of(V.page);
    for (int n = 0; n < NNAV; n++) {
        cui_push_id_int(ui, n);
        if (kit_nav_item(ui, "page", yc_tr(NAV[n].title), NAV[n].icon, n == cur && !searching)) {
            if (n != cur) V.page = NAV[n].tabs && V.tab[n] ? V.tab[n] : NAV[n].pages[0];
            V.query[0] = 0;
        }
        cui_pop_id(ui);
        cui_gap(ui, 4);
    }
}

void ui_settings_window(cui_ctx *ui) {
    V.rows_built = 0;
    kit_modal(ui, "settings", &V.open, .width = CARD_W, .height = CARD_H) {
        bool searching = V.query[strspn(V.query, " ")] != 0;
        const char *q = V.query + strspn(V.query, " ");
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
            kit_side_panel(ui, NAV_W) { nav(ui, searching); }
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                cui_row(ui, .width = CUI_FILL, .height = CUI_PX(HEADER_H), .align = CUI_ALIGN_CENTER, .pad_left = BODY_PAD, .pad_right = 12) {
                    char path[160];
                    page_path(V.page, path, sizeof path);
                    const char *server = V.page == SET_PAGE_SERVERS && !searching ? ui_servers_shown() : NULL;   /* (one server's details: its way back is in the page) */
                    if (server) yb_snprintf(path, sizeof path, "%s \xe2\x80\xba %.100s", TR(settings_page_servers), server);
                    kit_breadcrumb(ui, TR(settings_title), searching ? TR(settings_search_results) : path);
                    if (kit_tool(ui, "settings-close", KIT_TOOL_CLOSE, false, true, 0, TR(settings_close), KIT_BUTTON, KIT_BUTTON)) V.open = false;
                }
                int n = nav_of(V.page);
                if (!searching && NAV[n].tabs && !(V.page == SET_PAGE_SERVERS && ui_servers_shown())) tabs(ui, n);
                if (!searching && (V.page == SET_PAGE_SERVERS || V.page == SET_PAGE_SRVLOG)) { V.overflow = 0; own_body(ui, V.page); continue; }
                if (V.jump > 0) { cui_scroll_jump(ui, "settings-body", V.jump); V.jump = 0; }
                cui_scroll_info si = cui_scroll_get(ui, "settings-body");
                V.overflow = si.content_w > si.view_w + 0.5f ? si.content_w - si.view_w : 0;
                cui_scroll(ui, .id = "settings-body", .width = CUI_FILL, .height = CUI_FILL) {
                    cui_column(ui, .width = CUI_FILL, .pad_left = BODY_PAD, .pad_right = BODY_PAD, .pad_bottom = 24) {
                        if (searching) search_results(ui, q);
                        else if (NAV[n].tabs) page_body(ui, V.page);
                        else for (int k = 0; k < nav_pages(n); k++) page_body(ui, NAV[n].pages[k]);
                    }
                }
            }
        }
    }
}
