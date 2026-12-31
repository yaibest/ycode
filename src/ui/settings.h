/* The settings the window reads (settings.c): their keys, values and defaults, what the core
 * keeps of them (EV_SETTINGS, CMD_SETTINGS_SET) and what changing one does. The settings window
 * (views/settingsview.c) lays them out in pages; everything else reads ui_pref.
 *
 * A setting is an int: a switch 0 or 1, a number between min and max, or a choice, the index of
 * one of its values (written to JSON as that value's string). A font is the exception: a family
 * and where it was found, {"family": "JetBrains Mono", "path": "...", "face": 0} (ui_pref_font);
 * its int is 1 when one is chosen. The core keeps only those changed
 * from their default; one it sends that is out of range or of the wrong kind reads as the
 * default. Changing one applies here at once and goes to the core; its answer (EV_SETTINGS) is
 * taken unless a later change of this client's is still on its way. */
#ifndef YC_UI_SETTINGS_H
#define YC_UI_SETTINGS_H

#include <cui/cui.h>
#include <stdbool.h>

enum {
    PREF_LANGUAGE,          /* ui.language: auto, en-US, zh-CN */
    PREF_THEME,             /* ui.theme: light, dark, system */
    PREF_LAYOUT,            /* ui.layout: ide (A), thread (C), bench (the workbench, docs/design/product/layout-bench.md) */
    PREF_ANIMATIONS,        /* ui.animations */
    PREF_CODE_SIZE,         /* editor.fontSize: 9..24 */
    PREF_CARET,             /* editor.smoothCaret: off, snappy, gliding */
    PREF_STICKY,            /* editor.stickyScroll */
    PREF_SELECTION_SPACES,  /* editor.selectionWhitespace: spaces in the selection drawn as dots */
    PREF_PREVIEW_TABS,      /* files.previewTabs: one click opens a file in a preview tab */
    PREF_MD_LIVE,           /* files.markdownLive: a Markdown preview (alone, not beside its source) is edited as it looks */
    PREF_MD_TOOLBAR,        /* files.markdownToolbar: in it, words selected with the pointer get a bar of marks */
    PREF_NET_IMAGES,        /* files.networkImages: Markdown's https pictures fetched (F10; off: no request on its own) */
    PREF_DIFF_INLINE,       /* git.diffInline: the diff tab in one column */
    PREF_TERM_SIZE,         /* terminal.fontSize: 9..24 */
    PREF_TERM_PLACE,        /* terminal.placeThreadPage: panel, bottom (default; C: a tab of the panel, or a drawer under the content as A has) */
    PREF_FOLLOWUP,          /* chat.followUp: queue, steer (a message sent while the agent works; Cmd+Enter the other) */
    PREF_NOTIFY,            /* chat.notifications: a system notification when an agent ends (F11: the others below) */
    PREF_NOTIFY_FAILED,     /* chat.notifyFailed: when its turn fails */
    PREF_NOTIFY_WAITING,    /* chat.notifyWaiting: when it waits for your answer */
    PREF_AGENT_TOOLS,       /* agents.ycodeTools: the agents ycode runs get its MCP tools (list, read, start, wait threads) */
    PREF_AUTO_TOLD,         /* agents.autoApproveTold (batch 15 AA2): "allowed by YCode" switched on without the confirmation */
    PREF_NAMED_NO_ASK,      /* agents.namedNoAsk: a named role's start answered by ycode (J11; the core reads it) */
    PREF_INTROS_AUTO,       /* intros.auto: a project's intro written when work goes to it (plan 26; the core reads it) */
    PREF_TOOL_DENSITY,      /* chat.toolCalls: all, failed (finished ones that worked hidden), none (only what runs; thoughts too) */
    PREF_BG_TOLD,           /* app.backgroundTold: the note that the core works on with the windows closed was shown (not in the window) */
    PREF_CODE_FONT,         /* editor.fontFamily: the editor's (and the code's) font; none the system's code font */
    PREF_TERM_FONT,         /* terminal.fontFamily: the terminal's; none the editor's */
    PREF_STARTED_AT_ONCE,   /* agents.startedAtOnce: threads started by agents that work at once (G46; the core reads it) */
    PREF_UNATTENDED_ASK,    /* agents.unattendedAsk: minutes a request waits in a thread nobody is at, then refused (J52; the core) */
    PREF_RUN_TURNS,         /* agents.runTurns: an automation's run at most this many turns (J51; a bot's own over it; the core) */
    PREF_RUN_MINUTES,       /* agents.runMinutes: ... this many minutes */
    PREF_RUN_TOKENS_K,      /* agents.runTokensK: ... this many thousand tokens, 0 none (auto mode needs one somewhere) */
    PREF_WT_START,          /* git.worktreeStart: head, remote (a new worktree's start when the project has none remembered) */
    PREF_WT_CLEAN_DAYS,     /* git.worktreeCleanDays: merged, clean worktrees idle this many days deleted (0 off; the core reads it) */
    PREF_PROBLEMS,          /* editor.problems: the editor shows the file's problems (lint) */
    PREF_PROBLEM_TOOLS,     /* editor.problemTools: the installed checkers too (the core reads it, core/fs/checkers.c) */
    PREF_WORD_COMPLETE,     /* editor.wordComplete: this file's words offered at the caret, Tab takes one; off */
    PREF_PROBLEM_HINTS,     /* editor.problemHints: the hint level checks (code after return, a local never used); off */
    PREF_SUGGEST,           /* editor.suggest: the completion list while typing (names, keywords, words, paths); on */
    PREF_AUTO_CLOSE,        /* editor.autoClosePairs: a bracket or quote typed puts its closer after the caret; on */
    PREF_CONTINUE_COMMENTS, /* editor.continueComments: Return in a line comment starts the next line with it; on */
    PREF_INLINE_BLAME,      /* git.inlineBlame: after the caret's line, who changed it last (git blame); on */
    PREF_TRAY_ICON,         /* app.trayIcon: the resident process's icon in the menu bar; off, the process stays (ui/tray/tray.c reads it) */
    PREF_TERM_TITLES,       /* terminal.programTitles: a program's title (OSC 0 / 2) names its terminal's tab; on */
    PREF_TERM_NOTIFY,       /* terminal.notifications: a program's notification (OSC 9 / 777) and bell shown (term.c); on */
    PREF_DOCK_IDE,          /* dock.ide (batch 14): the project Dock in A: off, side (the rail), bottom, auto (UI_DOCK_*) */
    PREF_DOCK_BENCH,        /* dock.workbench: in the workbench, always one: side, bottom, auto (UI_DOCK_* less one) */
    PREF_RUNNING_GLOW,      /* chat.runningGlow: a light in the spectrum's colors running round the composer while its agent works; on */
    PREF_DOCK_TILES,        /* dock.tiles: how the project tiles without a picture look: solid (a color, its letters), plain
                             * (the interface's grey, letters in the project's color), gradient (a soft one, white letters) */
    PREF_DOCK_SPACES,       /* dock.spaces: with spaces made, the Dock shows the projects by space (dockpanel.c); off, one strip of
                             * them all. On (until 12-24 a choice of two others, "hover" and "one": read as on) */
    PREF_DOCK_AT,           /* dock.handle (12-14): where the bottom Dock's handle is and the Dock comes up: the status bar's
                             * middle, or the top of the message box (the status bar while none shows) */
    PREF_UPDATE_CHECK,      /* update.check: a check for a new version once a day (the core reads it; core/update/update.c); on */
    PREF_UPDATE_AUTO,       /* update.autoDownload: a new version downloaded without asking first; off */
    PREF_UPDATE_CHANNEL,    /* update.channel: stable, preview (a preview build: preview by default) */
    PREF_MD_MODE,           /* files.markdownOpens: source, split, preview (FILE_MODE_*): how a Markdown file's tab starts */
    PREF_TRANSLATE_SEND,    /* translation.send: the person's messages translated before they are sent (the core reads it; translation-send.md); off */
    PREF_UI_ZOOM,           /* ui.zoom: the whole interface's size, 80..150 percent in tens (UI_ZOOMS; cui_app_set_zoom) */
    PREF_BOTS,              /* bots.enabled (12-10): bots shown (the Bots section, the bot page, homes, automations); off by
                             * default: the roles alone (the core and the tray read it too; self tests: on) */
    PREF_THREADS_SHOWN,     /* threads.shown (12-24): the conversation layout's list: at least so many threads a project, then "N more…" */
    PREF_FILE_PICKER,       /* files.picker: system, builtin: how a file or folder is chosen here (a remote environment: always
                             * YCode's; views/filepick.c) */
    PREF_COUNT
};

enum { PREF_SWITCH, PREF_NUMBER, PREF_CHOICE, PREF_FONT };

typedef struct {
    const char *key;
    int kind;                       /* PREF_SWITCH, PREF_NUMBER, PREF_CHOICE */
    int dflt, min, max;             /* a choice: max is the last value's index */
    const char *const *values;      /* a choice's values as written to JSON */
} ui_pref_def;

const ui_pref_def *ui_pref_info(int p);
/* batch 9 (docs/design/remote/remote.md "设置分两类"): a setting is this computer's (the client's: the look, fonts, the
 * language, keys, notifications, the layout, its own updates) or the environment's (what the core does with the
 * projects: agents, git, bots, checkers, translation). Connected to a remote environment, the client's are read and
 * written through the local core only, the environment's through that environment's */
enum { PREF_SCOPE_CLIENT = 0, PREF_SCOPE_ENV };
int ui_pref_scope(int p);
int ui_pref_text_scope(int t);           /* a PREF_TEXT_*'s: all the environment's */
int ui_pref_key_scope(const char *key);  /* by its key (EV_SETTINGS' JSON): one not known is the environment's */
int ui_pref(int p);
void ui_pref_set(int p, int value);      /* applies it and sends it to the core */
bool ui_settings_loaded(void);
const char *ui_pref_theme(bool dark);    /* S6: the theme chosen for the dark (or light) look, "" the built-in */
void ui_pref_set_theme(bool dark, const char *id);           /* the core's settings came */
void ui_pref_set_json(const char *key, const char *json);   /* one not in the table (keys.bindings), its JSON; NULL none */
enum { LAYOUT_IDE = 0, LAYOUT_THREAD, LAYOUT_BENCH };   /* PREF_LAYOUT: A, C, the workbench (batch 14) */
void ui_pref_reset(int p);               /* back to its default */
enum { UI_ZOOMS = 8 };                   /* PREF_UI_ZOOM's values: 80, 90 ... 150 percent; 100 the default */
int ui_zoom_percent(int value);          /* a PREF_UI_ZOOM value's percent */
void ui_zoom_step(int d);                /* the keys: a size larger (+1), smaller (-1), back to 100 % (0) */
/* text settings (not in the table: their JSON a string): worktree step 3's location and branch prefix; the terminal's
 * shell (terminal.shell: a path or a name on the PATH, "" the system's default; the core reads it, core/term/termhost.c) */
/* the reply translation's (docs/design/agent/translation.md TR8; the core reads the agent, model and level): translation.agent
 * ("" Claude, else the first Claude or Codex one installed), .model and .effort ("" the cheapest, the lowest; they go with the
 * agent chosen), .language ("" the interface's); the errands' (docs/design/group/errand.md ER3): errands.agent, .model, .effort,
 * the same three, each group in this order */
enum { PREF_TEXT_WT_LOCATION, PREF_TEXT_WT_PREFIX, PREF_TEXT_TERM_SHELL, PREF_TEXT_TR_AGENT, PREF_TEXT_TR_MODEL, PREF_TEXT_TR_EFFORT,
       PREF_TEXT_TR_LANG, PREF_TEXT_TR_SEND_LANG, PREF_TEXT_STILL_ASK, PREF_TEXT_TR_SEL_OK, PREF_TEXT_COMPUTER_NAME,
       PREF_TEXT_ER_AGENT, PREF_TEXT_ER_MODEL, PREF_TEXT_ER_EFFORT, PREF_TEXTS };   /* SEND_LANG: translation.sendLanguage ("" English);
                                                                                     * STILL_ASK: agents.stillAsk (batch 15 AA4), what
                                                                                     * YCode still asks about when it answers for a
                                                                                     * thread, a comma or a new line between; the core's.
                                                                                     * TR_SEL_OK: translation.selectionAllowed, the
                                                                                     * direct endpoint ("api:<id>") the person let a
                                                                                     * selection go to (translation-select.md SL6);
                                                                                     * no row of its own.
                                                                                     * COMPUTER_NAME: remote.name, what
                                                                                     * devices call this computer ("" its
                                                                                     * host name; the core's, EV_HELLO;
                                                                                     * views/remoteview.c) */
const char *ui_pref_text(int which);                       /* "" its default */
void ui_pref_set_text(int which, const char *value);       /* "" or NULL: back to its default */
typedef struct { char family[128], path[1024]; int face; } ui_font_pref;
const ui_font_pref *ui_pref_font(int p);   /* a PREF_FONT's; family "" none chosen */
void ui_pref_set_font(int p, const char *family, const char *path, int face);   /* family NULL or "": none */
bool ui_pref_changed(int p);             /* not its default */
const char *ui_pref_seen_version(void);              /* ui.seenVersion: the version run last ("" none yet; views/whatsnew.c) */
void ui_pref_set_seen_version(const char *v);
const char *ui_pref_desk_modes(void);                /* ui.desktopResolutions: the resolutions chosen for other computers' displays, libyremote's JSON
                                                      * (yr_desk_host.dmodes_load; ui/desk/deskui.c); "" none */
void ui_pref_set_desk_modes(const char *json);
const char *ui_pref_remote_ports(void);             /* ui.remotePorts: the ports of this computer that lead to remote environments' (desk/rtools.c), by environment: libyremote's JSON
                                                     * (yremote/proto/lists.h); this computer's, whichever environment is current; "" none */
void ui_pref_set_remote_ports(const char *json);

void ui_settings_received(const char *json, int seq, bool from_home);   /* EV_SETTINGS (from_home: from this computer's core while a remote environment is current) */
void ui_settings_env_switched(void);   /* batch 9: another environment current: its answers counted afresh */
void ui_settings_frame(cui_ctx *ui);     /* each frame before the window: applies what changed (theme, motion) */

/* the settings window (views/settingsview.c) */
void ui_settings_open(int page);         /* -1: the page shown last */
void ui_settings_close(void);
void ui_settings_window(cui_ctx *ui);    /* each frame, over the window */
bool ui_settings_shown(void);
enum { SET_PAGE_GENERAL, SET_PAGE_APPEARANCE, SET_PAGE_EDITOR, SET_PAGE_FILES, SET_PAGE_AGENTS, SET_PAGE_ACCOUNTS, SET_PAGE_TERMINAL,
       SET_PAGE_ROLES, SET_PAGE_SKILLS, SET_PAGE_MCP, SET_PAGE_GIT, SET_PAGE_USAGE, SET_PAGE_STORAGE, SET_PAGE_PERMISSIONS, SET_PAGE_KEYS, SET_PAGE_ABOUT, SET_PAGE_REMOTE, SET_PAGE_ENVS, SET_PAGE_SERVERS, SET_PAGE_SRVLOG, SET_PAGES };   /* (REMOTE at the end: the numbers of the others kept) */
int ui_settings_test_rows(void);         /* self test: setting rows built last frame */
void ui_settings_test_scroll(float y);   /* self test: the body scrolled there next frame */
float ui_settings_test_overflow(void);   /* self test: how much wider the body's content is than its view (0: fits) */
void ui_settings_test_search(const char *q);
void ui_settings_test_close(void);
void ui_settings_test_font(int pref, const char *family);   /* that family picked as its row would ("": the default) */
void ui_settings_test_font_menu(int pref, const char *query);   /* its menu opened, the query typed (NULL: closed) */
int ui_settings_test_font_rows(void);    /* the font menu's rows built last frame */
void ui_settings_test_account(bool open);   /* the Agent page's "Add an account" dialog, a name typed */

/* values the parts read, kept in step with the settings */
extern float ui_code_font, ui_code_line, ui_term_font;
/* the code font and its line follow Editor > Font Size: 12 and 18 by default */
#define UI_CODE_FONT       ui_code_font
#define UI_CODE_LINE       ui_code_line

#endif
