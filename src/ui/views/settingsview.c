/* The settings window (⌘,, the sidebar's gear), after Winc's settings card
 * (crates/winc-app/src/view/settings.rs, layout/settings.rs, theme.rs SETTINGS_*; Apache-2.0):
 * a modal card over the whole window, the pages at the left under a search field, at the right
 * "Settings › Page" and the close button over the page's sections. Larger than Winc's (800 x 560):
 * ycode's pages hold more than an editor's (agents, and pages to come), 1040 x 720 at most.
 *
 * Most rows come from one table (ROWS): which page and section, the name and its description, the
 * setting (settings.h) and its control. The search field lists the rows whose name or description
 * has the query, grouped by page. A page that is more than rows (agents, shortcuts, about) builds
 * itself after its table rows; new pages add an entry to PAGES and either. */
#include "ui/ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

enum { CTL_SWITCH, CTL_STEPPER, CTL_SEGMENTED, CTL_SELECT };

typedef struct {
    int page, section;          /* SET_PAGE_*, the section's title (TR_*) */
    int label, desc;            /* TR_*; desc -1 none */
    int pref, control;          /* PREF_*, CTL_* */
} row_def;

static const row_def ROWS[] = {
    { SET_PAGE_GENERAL, TR_settings_group_language, TR_settings_language, -1, PREF_LANGUAGE, CTL_SELECT },
    { SET_PAGE_GENERAL, TR_settings_group_chat, TR_settings_followup, TR_settings_followup_desc, PREF_FOLLOWUP, CTL_SEGMENTED },
    { SET_PAGE_GENERAL, TR_settings_group_chat, TR_settings_notify, TR_settings_notify_desc, PREF_NOTIFY, CTL_SWITCH },
    { SET_PAGE_GENERAL, TR_settings_group_chat, TR_settings_density, TR_settings_density_desc, PREF_TOOL_DENSITY, CTL_SEGMENTED },
    { SET_PAGE_AGENTS, TR_settings_group_agent_tools, TR_settings_agent_tools, TR_settings_agent_tools_desc, PREF_AGENT_TOOLS, CTL_SWITCH },
    { SET_PAGE_APPEARANCE, TR_settings_group_theme, TR_settings_theme, -1, PREF_THEME, CTL_SEGMENTED },
    { SET_PAGE_APPEARANCE, TR_settings_group_layout, TR_settings_layout, TR_settings_layout_desc, PREF_LAYOUT, CTL_SEGMENTED },
    { SET_PAGE_APPEARANCE, TR_settings_group_interface, TR_settings_animations, TR_settings_animations_desc, PREF_ANIMATIONS, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_font, TR_settings_editor_size, -1, PREF_CODE_SIZE, CTL_STEPPER },
    { SET_PAGE_EDITOR, TR_settings_group_display, TR_settings_sticky_scroll, TR_settings_sticky_scroll_desc, PREF_STICKY, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_display, TR_settings_selection_spaces, TR_settings_selection_spaces_desc, PREF_SELECTION_SPACES, CTL_SWITCH },
    { SET_PAGE_EDITOR, TR_settings_group_display, TR_settings_smooth_caret, -1, PREF_CARET, CTL_SELECT },
    { SET_PAGE_FILES, TR_settings_group_opening, TR_settings_preview_tabs, TR_settings_preview_tabs_desc, PREF_PREVIEW_TABS, CTL_SWITCH },
    { SET_PAGE_TERMINAL, TR_settings_group_font, TR_settings_terminal_size, -1, PREF_TERM_SIZE, CTL_STEPPER },
    { SET_PAGE_TERMINAL, TR_settings_group_layout, TR_settings_term_place, TR_settings_term_place_desc, PREF_TERM_PLACE, CTL_SEGMENTED },
    { SET_PAGE_GIT, TR_settings_group_diff, TR_settings_diff_inline, TR_settings_diff_inline_desc, PREF_DIFF_INLINE, CTL_SWITCH },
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
    [SET_PAGE_GIT] = { TR_settings_page_git, CUI_ICON_GIT_BRANCH },
    [SET_PAGE_KEYS] = { TR_settings_page_keys, CUI_ICON_KEYBOARD },
    [SET_PAGE_ABOUT] = { TR_settings_page_about, CUI_ICON_INFO },
};

static struct {
    bool open;
    int page;
    char query[128];
    bool focus_search;          /* the search field takes the keyboard next frame */
    int rows_built;             /* self test */
} V;

void ui_settings_open(int page) {
    if (page >= 0 && page < SET_PAGES) V.page = page;
    if (!V.open) { V.query[0] = 0; V.focus_search = true; }
    V.open = true;
}

bool ui_settings_shown(void) { return V.open; }
int ui_settings_test_rows(void) { return V.rows_built; }
void ui_settings_test_search(const char *q) { snprintf(V.query, sizeof V.query, "%s", q ? q : ""); }
void ui_settings_test_close(void) { V.open = false; }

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
    case PREF_FOLLOWUP:
        out[0] = TR(settings_followup_queue);
        out[1] = TR(settings_followup_steer);
        return 2;
    case PREF_TERM_PLACE:
        out[0] = TR(settings_term_place_panel);
        out[1] = TR(settings_term_place_bottom);
        return 2;
    case PREF_LAYOUT:
        out[0] = TR(settings_layout_ide);
        out[1] = TR(settings_layout_thread);
        return 2;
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

/* ---- a row ---- */

static void build_row(cui_ctx *ui, int i) {
    const row_def *r = &ROWS[i];
    const ui_pref_def *d = ui_pref_info(r->pref);
    char id[32];
    snprintf(id, sizeof id, "set-%s", d->key);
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
    }
    if (kit_setting_end(ui)) ui_pref_reset(r->pref);
    V.rows_built++;
}

/* the table's rows of `page`, a section for each run of one section title */
static void table_rows(cui_ctx *ui, int page) {
    int section = -1;
    bool open = false;
    for (int i = 0; i < NROWS; i++) {
        if (ROWS[i].page != page) continue;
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

/* the command that logs a profile of Claude Code or Codex in, in its own folder; false for others */
static bool login_command(const ui_agent *a, char *out, size_t cap) {
    const ui_agent *b = a->base ? model_agent(a->base) : NULL;
    const char *driver = b && b->detail ? b->detail : "";
    if (!a->home) return false;
    if (!strncmp(driver, "claude", 6)) snprintf(out, cap, "CLAUDE_CONFIG_DIR=%s claude", a->home);
    else if (!strncmp(driver, "codex", 5)) snprintf(out, cap, "CODEX_HOME=%s codex login", a->home);
    else return false;
    return true;
}

/* "Add an account" (research/ycode-多账号与多供应商设计.html 2): Claude Code or Codex, a name, a folder; the core
 * writes it into agents.json and links the folder's sessions to the CLI's default ones (core/agent/accounts.c) */
static struct { bool open; int cli, how; char name[64], folder[256], key[300]; } ACC;
static const char *const ACC_CLI[] = { "claude-code", "codex-cli" };

/* an account just added, logged in once it is in the catalog (its login started on its row: views/providerview.c) */
static struct { char name[64], base[96]; char how[32], key[300]; double until; } PENDING;
static const char *const HOW[2][3] = { { "claudeai", "console", "sso" }, { "chatgpt", "chatgptDeviceCode", "apiKey" } };

/* self test: an account added as the dialog adds it, of any base (a mock's), logged in once listed */
void ui_account_test_add(cui_ctx *ui, const char *base, const char *name, const char *folder, const char *how) {
    ui_agent_account_add(base, name, folder);
    snprintf(PENDING.name, sizeof PENDING.name, "%s", name);
    snprintf(PENDING.base, sizeof PENDING.base, "%s", base);
    snprintf(PENDING.how, sizeof PENDING.how, "%s", how);
    PENDING.key[0] = 0;
    PENDING.until = cui_time(ui) + 15;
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
    snprintf(ACC.folder, sizeof ACC.folder, ACC.cli ? "~/.codex-%s" : "~/.claude-%s", ACC.name[0] ? ACC.name : "2");
    for (char *c = ACC.folder; *c; c++) *c = *c == ' ' ? '-' : (char)tolower((unsigned char)*c);
}

static void copy_button(cui_ctx *ui, const char *text) {   /* a command to copy */
    if (kit_icon_button(ui, CUI_ICON_COPY, TR(settings_agent_copy_login))) cui_set_clipboard_text(ui, text);
}

void ui_settings_test_account(bool open) {   /* self test: the dialog as "Add Account…" opens it */
    ACC.open = open;
    snprintf(ACC.name, sizeof ACC.name, "Work");
    account_folder_default();
}

static void account_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(settings_account_title), &ACC.open, .width = 480, .description = TR(settings_account_desc)) {
        const char *names[2] = { model_agent(ACC_CLI[0]) ? model_agent(ACC_CLI[0])->name : "Claude Code",
                                 model_agent(ACC_CLI[1]) ? model_agent(ACC_CLI[1])->name : "Codex" };
        if (kit_segmented(ui, "account-cli", names, 2, &ACC.cli)) { account_folder_default(); ACC.how = 0; }
        int f = 0, g = 0;
        cui_column(ui, .width = CUI_FILL, .gap = 4) {   /* each label with its field */
            kit_text(ui, TR(settings_account_name), .small = true, .tone = KIT_TONE_DIM);
            char was[64];
            snprintf(was, sizeof was, "%s", ACC.name);
            f = kit_input(ui, "account-name", ACC.name, sizeof ACC.name, .framed = true, .autofocus = true);
            if (strcmp(was, ACC.name)) account_folder_default();   /* the folder follows the name until it is typed in */
        }
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            kit_text(ui, TR(settings_account_folder), .small = true, .tone = KIT_TONE_DIM);
            g = kit_input(ui, "account-folder", ACC.folder, sizeof ACC.folder, .framed = true);
        }
        /* how it logs in (the CLI's own ways: core/agent/login.c), started as soon as it is added */
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            kit_text(ui, TR(settings_account_how), .small = true, .tone = KIT_TONE_DIM);
            const char *hows[2][3] = { { TR(settings_account_how_claudeai), TR(settings_account_how_console), TR(settings_account_how_sso) },
                                       { TR(settings_account_how_chatgpt), TR(settings_account_how_device), TR(settings_account_how_apikey) } };
            kit_segmented(ui, "account-how", hows[ACC.cli], 3, &ACC.how);
        }
        bool by_key = ACC.cli == 1 && ACC.how == 2;
        if (by_key) kit_input(ui, "account-key", ACC.key, sizeof ACC.key, .framed = true, .password = true, .placeholder = TR(accounts_apikey));
        kit_text(ui, by_key ? TR(settings_account_after_key) : TR(settings_account_after), .small = true, .tone = KIT_TONE_DIM);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "account-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) ACC.open = false;
            bool ok = ACC.name[0] && ACC.folder[0] && (!by_key || ACC.key[0]);
            if ((kit_button(ui, "account-add", TR(settings_account_add), KIT_BUTTON_PRIMARY, ok) || ((f | g) & CUI_SUBMITTED)) && ok) {
                ui_agent_account_add(ACC_CLI[ACC.cli], ACC.name, ACC.folder);
                snprintf(PENDING.name, sizeof PENDING.name, "%s", ACC.name);   /* logged in when the catalog has it */
                snprintf(PENDING.base, sizeof PENDING.base, "%s", ACC_CLI[ACC.cli]);
                snprintf(PENDING.how, sizeof PENDING.how, "%s", HOW[ACC.cli][ACC.how]);
                snprintf(PENDING.key, sizeof PENDING.key, "%s", by_key ? ACC.key : "");
                PENDING.until = cui_time(ui) + 15;
                ACC.open = false;
            }
        }
    }
    if (!ACC.open) memset(ACC.key, 0, sizeof ACC.key);   /* not kept in the window */
    ui_account_pending_login(cui_time(ui));
}

/* one of the catalog's rows: its name, what it is, copy its login, remove it (agents.json's), whether it can run */
static void agent_row(cui_ctx *ui, int i) {
    {
        {
            const ui_agent *a = &M.agents[i];
            const ui_agent *b = a->base ? model_agent(a->base) : NULL;
            char desc[400];
            if (b && a->home) TRF(desc, sizeof desc, settings_agent_profile, TS("base", b->name), TS("home", a->home));
            else snprintf(desc, sizeof desc, "%s", a->detail ? a->detail : "");
            cui_push_id_int(ui, i);
            kit_setting_begin_ex(ui, "agent", a->name, &(kit_setting_opts){ .description = desc });
            char login[400];
            if (login_command(a, login, sizeof login)) copy_button(ui, login);
            if (a->user && kit_icon_button(ui, CUI_ICON_TRASH_2, TR(settings_agent_remove))) ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, a->id, NULL, 0, 0);
            const char *state = a->available ? TR(settings_agent_available) : a->missing ? TRS(settings_agent_needs, TS("name", a->missing)) : TR(settings_agent_missing);
            kit_text(ui, state, .small = true, .tone = a->available ? KIT_TONE_ADDED : KIT_TONE_DIM, .nowrap = true);
            kit_setting_end(ui);
            cui_pop_id(ui);
        }
    }
}

/* the CLIs found (accounts and providers have a page of their own: providerview.c) */
static void agents_page(cui_ctx *ui) {
    kit_section(ui, TR(settings_group_agents)) {
        if (!M.nagents)
            kit_setting_begin_ex(ui, "agents-none", TR(settings_agents_none), &(kit_setting_opts){ 0 }), kit_setting_end(ui);
        for (int i = 0; i < M.nagents; i++) if (!M.agents[i].home && !M.agents[i].url) agent_row(ui, i);
    }
    cui_gap(ui, 8);
    cui_row(ui, .width = CUI_FILL, .gap = 8) {
        if (kit_button(ui, "agents-scan", TR(settings_agents_scan), KIT_BUTTON_NEUTRAL, true)) ui_cmd(CMD_REFRESH_AGENTS, 0, 0, NULL, NULL, 0, 0);
    }
}

/* "Add an account" for the CLI (0 Claude Code, 1 Codex): opened from its card on the Accounts page */
void ui_account_open(int cli) {
    ACC.open = true;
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

static void keys_page(cui_ctx *ui, const char *q) {
    bool any = false;
    for (int k = UI_K_NONE + 1; k < UI_K_COUNT; k++) {
        const char *name = ui_key_name(k), *keys = ui_keys(k);
        if (!name || !keys || (q && !has_query(name, q) && !has_query(keys, q))) continue;
        if (!any) { kit_section_begin(ui, q ? TR(settings_page_keys) : TR(settings_group_keys)); any = true; }
        cui_push_id_int(ui, k);
        kit_setting_begin_ex(ui, "key", name, &(kit_setting_opts){ 0 });
        kit_keycap(ui, keys);
        kit_setting_end(ui);
        cui_pop_id(ui);
        V.rows_built++;
    }
    if (any) { kit_section_end(ui); cui_gap(ui, GROUP_GAP); }
}

static void paint_logo(cui_ctx *ui, cui_rect r, void *user) { (void)user; ui_icon_logo(ui, r.x, r.y, r.w); }

static void about_page(cui_ctx *ui) {
    cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6, .pad_top = 24, .pad_bottom = 24) {
        ui_painted(ui, "about-logo", CUI_PX(72), CUI_PX(72), paint_logo, NULL, 0);
        cui_box(ui, .height = CUI_PX(6)) {}
        kit_title(ui, "ycode");
        kit_text(ui, TR(settings_about_tagline), .tone = KIT_TONE_MUTED);
        if (kit_link(ui, "about-version", TRS(settings_version, TS("version", YCODE_VERSION_TEXT)))) {
            cui_set_clipboard_text(ui, YCODE_VERSION_TEXT);
            kit_toast(ui, TR(settings_version_copied), 0);
        }
    }
    static const char *const parts[][2] = {
        { "CUI", "MIT" }, { "libuv", "MIT" }, { "yyjson", "MIT" }, { "SQLite", "Public Domain" },
        { "libghostty-vt", "MIT" }, { "Wuffs", "Apache-2.0" }, { "Winc", "Apache-2.0" },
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
           has_query(yc_tr(PAGES[r->page].title), q);
}

static void search_results(cui_ctx *ui, const char *q) {
    bool any = false;
    for (int page = 0; page < SET_PAGES; page++) {
        bool open = false;
        for (int i = 0; i < NROWS; i++) {
            if (ROWS[i].page != page || !row_matches(i, q)) continue;
            if (!open) { kit_section_begin(ui, yc_tr(PAGES[page].title)); open = true; }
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

static void nav(cui_ctx *ui, bool searching) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(HEADER_H), .align = CUI_ALIGN_CENTER) {
        bool focused = false;
        kit_search_field(ui, "settings-search", V.query, sizeof V.query, TR(settings_search_placeholder), V.focus_search, &focused);
        V.focus_search = false;
    }
    for (int i = 0; i < SET_PAGES; i++) {
        cui_push_id_int(ui, i);
        if (kit_nav_item(ui, "page", yc_tr(PAGES[i].title), PAGES[i].icon, i == V.page && !searching)) { V.page = i; V.query[0] = 0; }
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
                    kit_breadcrumb(ui, TR(settings_title), searching ? TR(settings_search_results) : yc_tr(PAGES[V.page].title));
                    if (kit_tool(ui, "settings-close", KIT_TOOL_CLOSE, false, true, 0, TR(settings_close), UI_BUTTON, UI_BUTTON)) V.open = false;
                }
                cui_scroll(ui, .id = "settings-body", .width = CUI_FILL, .height = CUI_FILL) {
                    cui_column(ui, .width = CUI_FILL, .pad_left = BODY_PAD, .pad_right = BODY_PAD, .pad_bottom = 24) {
                        if (searching) search_results(ui, q);
                        else {
                            table_rows(ui, V.page);
                            if (V.page == SET_PAGE_AGENTS) agents_page(ui);
                            else if (V.page == SET_PAGE_ACCOUNTS) accounts_page(ui);
                            else if (V.page == SET_PAGE_KEYS) keys_page(ui, NULL);
                            else if (V.page == SET_PAGE_ABOUT) about_page(ui);
                        }
                    }
                }
            }
        }
    }
}
