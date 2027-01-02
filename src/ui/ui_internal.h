/* What the UI's files share. The window is built from these parts:
 *
 *   main.c        the frame loop: events from the core, then the view; `--core` runs the core instead (no window)
 *   link_socket.c the link to a core of its own process (proto/link.h): its connection, starting it, reconnecting
 *   link_ssh.c    batch 9: the link to a remote environment's core by ssh and its bridge (ui/link_ssh.h)
 *   askpass.c     batch 9: this program as ssh's SSH_ASKPASS: the question to the window, its answer to ssh
 *   env.c         batch 9: the window's current environment: switching (the home link kept), identity, the directory's commands
 *   model.c       the read model, built from core events
 *   (../client/)  the copies of resources the views use (client/res.h) and the libnpf link (client/link_npf.h):
 *                 shared with the phone apps (client/client.h has the table)
 *   actions.c     user actions that become core commands, and the dialogs they open
 *   session.c     the window's state, saved and restored: each root's tabs and panes, back and forward
 *   views/turnsview.c  plan 26 step 3b: what a turn changed in the other folders it worked in, going back there, its undo
 *   trees.c       plan 25: the worktrees attached to a conversation besides its own (ui/trees.h): the copy, their commands
 *   spaces.c      batch 23: the spaces in the window (ui/spaces.h): the projects last used, which space shows, the commands
 *   groups.c      plan 26: project groups: their members, the command, which member's folder the views are on
 *   leads.c       plan 30: the projects' lists of work (ui/leads.h): each in short, as the views read them, the person's commands
 *   keys.c        the shortcut table: the keys menus, the palette and tooltips show
 *   settings.c    the settings (settings.h): values, defaults, the core's copy, what a change does
 *   lang/         the interface's text in the language chosen (tr.h); tr_table.c, tr_ids.h generated from locales/
 *   waker.c       how often the core's events wake the window: at once in front, ten times a second beside it, five unseen
 *   view.c        the frame: shortcuts, toasts, what goes in the cards
 *   (the kit)     ykit (third_party/ykit, a submodule: yaibest/ykit): the components the views share
 *                 (ykit/kit.h), the palette, the line icons, the motion clock, text fitting, the sizes (ykit/look.h,
 *                 metrics.h), split.c and stack.c; ycode gives it its words, marks and code colors (look/kithost.c)
 *   look/         how things look
 *     kithost.c   what ycode gives ykit (kit_host): its words, shortcuts, marks, code colors, its themes
 *     themefile.c theme files: a theme's tokens from JSON (the palette's derivation is ykit's)
 *     themes_builtin.c  the built-in themes after Night and Day: common IDEs' and editors' colors (no CUI)
 *     brandmarks.c  the agents' and makers' marks and ycode's own drawn as tinted textures (ui_icon_brand, ui_icon_logo)
 *     fileicons.c file and symbol icons (filekinds_table.c: generated, do not edit)
 *     brandfill.c the agents' and model makers' marks filled (brandicons_table.c: generated from third_party/lobe-icons by
 *                 tools/gen-brand-icons.py, do not edit); brandmarks.c draws them (ui_icon_brand)
 *     fonts.c     system fonts: the Chinese one at start, then one per script as characters turn up
 *     fontface.c  finding a face in a font collection by its PostScript name; a face's family, style and pitch
 *     fontlist.c  the font families installed here, for the font settings (a scan on a thread of its own)
 *     syncolor.c  syntax colors: the lexer's tokens as CUI spans
 *     thumbs.c    thumbnails of pasted pictures for the composer's chips (Wuffs, cropped and scaled small)
 *     pictures.c  pictures of a folder (a Markdown file's) as textures, from RK_IMAGE's pixels, within a budget
 *     userthemes.c  the user's own themes (RK_THEMES): parsed, added to the registry, the broken ones kept with why
 *     usersyntax.c  the user's language files (RK_SYNTAXES): a language set built on a thread, swapped in between frames (Y4, Y5)
 *   views/        the parts of the window
 *     chrome.c    the window's frame (Winc's): the cards, top bars, view switch, status bar
 *     dock.c      the project Dock (batch 14): the projects as tiles, a rail beside the sidebar or along the status bar
 *                 (dock_internal.h: what these share)
 *     dockpanel.c  the Dock's projects by space: a panel over the status bar, or the rail widened
 *     dockdrag.c  what is in the Dock, a project or a space dragged in it, what is lifted
 *     dockdrop.c  where a dragged one would go: a function of rectangles and a place (no window; a unit test)
 *     dockhint.c  "group by folder?", over the Dock once
 *     spacedlg.c  the spaces' menus and dialogs: made, projects chosen, renamed, grouped by folder
 *     projpick.c  projects chosen, everywhere they are: several in a dialog or a page, one in a popover or a menu (projpick.h)
 *     groupview.c  project groups (plan 26): made and changed, which member the views are on, the strip over the message box
 *     grouplist.c  project groups listed (plan 27): their section of the sidebar, the members in the files and Git views, a blank page's
 *     groupcommit.c  plan 26 step 3d: several members' changes committed at once, a commit in each
 *     introview.c  a project's "Introduction..." (plan 26): the six lines of what it is, written or edited
 *     sidebar.c   the sidebar: the project button, then the view (files, search, git), the threads panel at its foot
 *     threadpage.c  C's thread page: the conversation in the middle, the root's panel beside it (tabs, views, launcher)
 *     importview.c  "Import sessions": Claude Code's and Codex's own sessions (RK_IMPORTS), made threads
 *     remoteview.c  batch 9: the settings page "Devices & remote": this computer as a host, the devices that came to it
 *     envview.c     batch 9: the environments: switching, connecting by SSH, one that cannot be reached
 *     serversview.c plan 22: the settings page "Servers": the list, one server, what was done on them (ui/servers.h)
 *     serverdlg.c   plan 22: its dialogs, and the questions of ssh (EV_SRV_ASK)
 *     serverfiles.c plan 22: a server's files, and those on their way (RK_SRVDIR, RK_SRVXFERS)
 *     filepick.c    choosing a file or a folder: the system's dialog, or YCode's over RK_BROWSE (a remote environment's always)
 *     platfield.c   batch 9: the platform's field (an address looked up, a link, a config; the official one offered)
 *     history.c     a file's merge conflicts resolved; the recent commits and one's patch (F7)
 *     bots.c        bots: the dialog that makes one, its draft opened once its folder is there; an automation's form; the tray started
 *     botskills.c a bot's own skills: the settings' section, one that waits, the note that learned one, one whole (RK_BOT_SKILLS)
 *     qr.c        a text as a QR code, for a phone's camera
 *     botchannels.c a bot's channels in its settings: Telegram's token, state, owner to confirm, members, access asked for
 *     bothome.c     the bot page's overview: what waits for the owner, what works, its automations, what went on lately (RK_BOT_HOME)
 *     botmemory.c   a bot's memory: the lines waiting for the owner, the facts (edited, forgotten), the changes (undone)
 *     botcards.c    a bot's cards in its conversation: an automation it made, what it asks its owner
 *     botpage.c     the bot page: its conversation (its header, the others in its menu) beside its panel (overview, one automation, memory, settings)
 *     sidepage.c    a page with a panel beside its conversation (sidepage.h): where that is and how it opens; the bot page's, the list of work's
 *     leadpanel.c, leadlist.c, workhead.c, workcards.c, workview.c, leadlog.c, leadset.c, leaddlg.c  plan 30: a project's list of work beside its main
 *                   conversation and those that do its items: lead_internal.h has who draws what
 *     askbody.c     a request a conversation stopped on, answered in a card where that is not in front
 *     roles.c     roles: RK_ROLES (the bots' records too), avatars, the settings' Roles page, a role's card
 *     roleform.c  the fields a role's card and a bot's settings share (roleform.h)
 *     botsettings.c a bot's settings, in its page's panel
 *     botmove.c     plan 29 BR6: a bot moved to another computer; where a new one lives
 *     threadlist.c  the thread list: waiting ones pinned (answered in place), then each project's newest
 *     activity.c    the activity at the thread list's foot, with spaces made: what every space's threads are at (threadlist_internal.h)
 *     files.c     the files panel: the folder tree and a preview
 *     searchview.c  the sidebar's search across the folder (core/fs/search.c)
 *     gitview.c   the sidebar's Git view (grouped changes with boxes, commit card, discard) and the diff tab
 *     annotate.c  review notes on a diff: written on a change, gathered over the diff, sent to the agent as one message
 *     branches.c  the status bar's branch card: find, switch, make a branch; pull, push, fetch
 *     tabs.c      the tabs of the main card, and what each shows
 *     panes.c     the main card's split tree of panes: dividers, drop to split, which tab each pane shows
 *     chat.c      the conversation: header, items (virtualized), turn controls
 *     translate.c a reply's actions (copy, votes, translate) and its translation under them (RK_TRANSLATION; translation.md)
 *     seltr.c     a selection translated in a popover by it (RK_TEXT_TRANSLATION; translation-select.md)
 *     update.c    the in-app update: a new version's dialog, "restart to update", the About page's section (RK_UPDATE)
 *     whatsnew.c  "What's new": the changelog compiled in (whatsnew_data.c from changelog/), told once after an update
 *     ownrow.c    plan 25: ycode's own tools' rows, threads sent out as cards, lists to click (chat_internal.h: what it shares with chat.c)
 *     wokerow.c   plan 30: the turns a project's list of work woke its main conversation for, folded into a row
 *     treecard.c  plan 25: a worktree the agent made, as a card in the conversation; which folder it works in
 *     msgcard.c   J60: a message from another thread (a report, a task) as cards; client/msgcard.c reads them (pure, fuzzed)
 *     mdtext.c    the conversation's Markdown (answers, reports, translations, cards): its options, its links followed
 *     reswait.c   a resource not here yet: placeholders while it is on its way, why and "try again" when it cannot be had
 *     codeblock.c the conversation's code blocks: the editor's colors on group_bg, copy on hover, long ones folded
 *     toolview.c  a tool call's detail (core/agent/tooldetail.h) drawn: a command whole, an edit's diffs; the approval card's too
 *     srvask.c    a request to do something on a server, in the request card (plan 22)
 *     ownask.c    a request to call one of ycode's own tools, there: every argument said (plan 25)
 *     ownbot.c    plan 25: the rows of what a bot did with its own tools, its automations' and questions' cards on them
 *     ownsrv.c    plan 25: the rows of what was done on a server, for ownrow.c: how it ended, where it goes
 *     ownwork.c   plan 30: the rows of what was done with the project's list of work, for ownrow.c: the item it goes to, a card of those added
 *     question.c  the agent's questions (AskUserQuestion, request_user_input) as a form in the composer's place
 *     diagram.c   ```mermaid diagrams drawn from diagram/'s scenes, in the preview and the conversation
 *     composer.c  the message box and the agent / mode / model pickers
 *     picker.c    quick open (⌘P), the command palette and go to line (text/fuzzy.c ranks)
 *     settingsview.c  the settings window (⌘,): pages at the left, their groups of settings at the right (Winc's)
 *     providerview.c  the Agent page's providers and the dialog that adds or changes one (its models fetched, ticked)
 *     permsview.c the settings' Permissions page: what the system lets ycode reach (RK_PERMS), how to give the rest
 *     mcpview.c   the settings' MCP page: ycode's servers, Claude Code's own (importable), the repository's .mcp.json (RK_MCP)
 *     skillsview.c  the settings' Skills page: every skill on disk, who sees it, a link or not (RK_SKILLS)
 *     storageview.c the settings' Storage page: the worktrees ycode made, their size, kept, deleted, restored
 *     usageview.c the settings' Usage page: the statistics (RK_USAGE: figures, bars, calendar, ranking) and each agent's usage limits
 *   editor/       the editor: YKit's (third_party/ykit, ykit/editor.h: the text, caret, selection, undo, find, folds,
 *                 typing, completion, the analysis thread) with ycode's pieces of it, given in kit_editor_host
 *     edhost.c    what ycode gives YKit's editor (words, keys, settings, the core's data, the pieces below); the panes' views
 *     park.c      documents opened (a large one on a thread of its own), parked, closed, backed up; disk changes
 *     edmenu.c    the context menu's actions that are ycode's: format (the core), the selection or its problems to the agent
 *     links.c     following a link or a path: Cmd+click, F12, the Markdown preview's links
 *     blame.c     the caret line's blame (git.inlineBlame): who changed it last, its card
 *     nav.c       go to definition, find usages
 *     mdlive.c    the Markdown preview edited as it looks: its caret, clicks, keys (the document is the editor's)
 *     mdinsert.c  in that preview: the "/" list that puts in headings, tables.., the toolbar over a selection
 *     mdtools.c   in that preview: a table's "+" bars and row and column menus, a code block's language
 *     mdpaste.c   in that preview: an address, cells, a web page or a picture pasted as Markdown
 *     mdwrite.c   writing in a Markdown document: Return, Backspace, Tab in the preview, the commands (bold, lists, tables)
 *     mdpreview.c the Markdown preview: the text 880 at most, centered; its outline (dashes, a list on hover, pinned)
 *   term/         terminals
 *     term.c      the terminal emulators (libghostty-vt), drawn cell by cell; Kitty images' PNG by media/image.c
 *     termpanel.c the terminal panel across the window: a root's terminals (shared by its threads), a tab each, maximize, hide
 *   tray/tray.c   the resident process's tray (`ycode --core`: the core on a thread, this on the main one; base, proto,
 *                 os, lang, ykit's ykit/tray.h; no CUI): the menu bar item
 *   desk/         plan 19: the remote desktop (desk.h): libyremote's control page (yremote/ui/desk.h) over the main content,
 *                 its sidebar row, the grants from the environment's core (deskui.c; deskui_none.c without it); a remote
 *                 environment's files and ports (rtools.h, rtools.c; docs/remote.md "文件和端口") and which of the two pages
 *                 shows (deskpage.c)
 *   layout/       the layouts as what they do (layout.h, docs/design/product/layout-composition.md)
 *     presets.c   A's and C's rows: a thread as a tab or the page, which projects the list has, where the views open
 *     tree.c      a layout's geometry as data (tree.h), built each frame; presets.c has A's and C's trees
 *     (split.c, stack.c: ykit's: ykit/split.h, ykit/stack.h)
 *   test/         selftest.c (YCODE_SELFTEST*), bench.c (YCODE_BENCH), record.c (YCODE_RECORD: frames for a video),
 *                 scenes.c (YCODE_SCENE: the website's scenes), bottests.c (the bots' self tests; bottests_chan.c: their channels'),
 *                 spacetests.c (the spaces' of batch 23), owntests.c (batch 25's: ycode's own tools), treetests.c (an agent's worktrees),
 *                 looktests.c (batch 26's: agents sent to find something out), leadtests.c (plan 30's: the list of work), leadpaneltests.c (its panel), listtests.c (what is in which list, what stays put),
 *                 knowtests.c (what a session was told of itself, over its sleep)
 *
 * Every part reads the read model (M) and acts only through actions.c. ui/ never includes
 * core/: it reaches the core through proto/ (msg.h, link.h) only (tools/check-deps.sh). */
#ifndef YC_UI_INTERNAL_H
#define YC_UI_INTERNAL_H

#include "proto/msg.h"
#include "ui/model.h"
#include "ui/spaces.h"
#include "ui/trees.h"
#include "ui/leads.h"
#include <ykit/metrics.h>
#include <ykit/theme.h>
#include <ykit/look.h>
#include <ykit/kit.h>
#include <ykit/editor.h>
#include "ui/lang/tr.h"
#include "ui/settings.h"
#include "ui/layout/layout.h"
#include <cui/cui.h>

#define UI_CONTENT_WIDTH 780.0f


/* icons.c: the mark of an agent (its id) or of a model's maker (its name), size x size from (x, y), tinted; false: none known */
bool ui_icon_brand(cui_ctx *ui, const char *agent_or_model, float x, float y, float size, cui_color c);
bool ui_brand_known(const char *agent_or_model);   /* kithost.c: it has a mark */
void ui_icon_logo(cui_ctx *ui, float x, float y, float size);   /* ycode's own icon (packaging/icons) */
void ui_icon_status_lock(cui_ctx *ui, float cx, float cy, bool open, cui_color c);
void ui_icon_folder(cui_ctx *ui, float x, float y, bool open, cui_color c);   /* 15 x 12, (x, y) its top left (fileicons.c) */
void ui_icon_file(cui_ctx *ui, float x, float cy, const char *name, bool dark); /* the mark for the file's kind, in its color */
void ui_icon_file_faded(cui_ctx *ui, float x, float cy, const char *name, bool dark, float alpha);   /* the same, that much opaque */

/* ---- icons of ycode's own (brandmarks.c, fileicons.c); the line icons are ykit's (ykit/look.h) ---- */



/* ---- the built-in themes after Night and Day (themes_builtin.c: common IDEs' colors; given to the kit at the start) ---- */
int yc_themes_more(const kit_theme_tokens **out);

/* ---- theme files (themefile.c) ---- */
#include "ui/look/themefile.h"

/* ---- what ycode gives ykit (kithost.c): once at the start, before any theme or frame ---- */
void ui_kit_host_install(void);

/* ---- syntax colors (syncolor.c): the lexer's tokens as CUI spans ---- */

struct yb_language;
void ui_syntax_colors(cui_theme *t, const kit_palette *p);          /* the palette's syntax colors into CUI's kinds */
cui_color ui_syntax_kind_color(const kit_palette *p, cui_syntax_kind k);   /* the color of a span's kind */
const struct yb_language *ui_syntax_for_path(const char *path, const char *text);
const struct yb_language *ui_syntax_for_fence(const char *lang);   /* NULL when unknown */
cui_syntax_span *ui_syntax_spans(const struct yb_language *l, const char *text, size_t len, int *count);   /* malloc'd, NULL when none */
/* the same with scratch of the caller's (one per thread): from a thread of the UI's own (the diff's colors, model.c) */
typedef struct ui_syn_scratch ui_syn_scratch;
ui_syn_scratch *ui_syn_scratch_new(void);   /* free() when done */
cui_syntax_span *ui_syntax_spans_with(const struct yb_language *l, const char *text, size_t len, int *count, ui_syn_scratch *s);

/* ---- the person's language files (usersyntax.c, Y4, Y5: docs/design/editor/custom-syntax.md) ---- */
struct yb_syn_set;
struct yb_syn_file_result;
const struct yb_syn_set *ui_syn_set(void);       /* the UI thread's language set (never NULL): every lookup of a language */
const struct yb_syn_set *ui_syn_hold(void);      /* the same for a thread of the UI's own: its languages used only until */
void ui_syn_drop(const struct yb_syn_set *s);    /* ...this (a set replaced meanwhile is kept till then) */
const struct yb_language *ui_syn_detect(const char *path);   /* by file name in ui_syn_set (plain text when unknown) */
struct yb_syn_set;
bool ui_syn_put(struct yb_syn_set *s, struct yb_syn_set **old);   /* usersyntax.c's swap: s current, *old retired and held once */
int ui_syn_retired(void);                        /* sets replaced and still held (self test) */
void ui_syntaxes_frame(void);                    /* each frame: RK_SYNTAXES built, the set swapped in */
int ui_syntax_files(const struct yb_syn_file_result **out);   /* the current set's files and what became of each */
int ui_syntax_more(void);                        /* files left out past YB_SYN_FILES */
long ui_syntax_swaps(void);                      /* sets swapped in (self test) */
void ui_nav_syntax_changed(void);                /* nav.c: the same for the definitions card's */

/* ---- a document and its file changing on disk (docsync.c) ---- */

#include "text/text.h"
#include "syntax/symbols.h"
#include "text/docsync.h"   /* (ybase: yb_sync_apply, yb_sync_merge) */


/* ---- chrome (chrome.c) ---- */

enum { VIEW_FILES = 0, VIEW_SEARCH, VIEW_GIT };   /* the sidebar's views; the threads are in the panel at its foot */
void ui_window(cui_ctx *ui);   /* chrome.c: the title bar, the layout's tree (ui_lay()), the status bar */
void ui_set_view(cui_ctx *ui, int view);
void ui_view_switch(cui_ctx *ui);
void ui_preview_modes(cui_ctx *ui);               /* chrome.c: Markdown's source / split / preview, when the active tab previews */
extern float ui_main_card_h;   /* chrome.c, each frame: the main card's height above the terminal (the term split's) */
void ui_frame_page_left(cui_ctx *ui);   /* chrome.c: the left end of a bar over the main content (the sidebar's button while it is closed) */
void ui_drag_area(cui_ctx *ui, const char *id, cui_size w);   /* chrome.c: an empty part of a bar in the title bar's band: moves the window */                 /* chrome.c: the files / search / Git switch (A's top bar, C's drawer) */
enum { ICON_SIDEBAR, ICON_SIDEBAR_CLOSED, ICON_PLUS, ICON_REFRESH, ICON_ADD_FILE, ICON_ADD_FOLDER, ICON_COLLAPSE_ALL,
       ICON_LOCATE, ICON_MORE, ICON_GEAR, ICON_CLOSE, ICON_NEW_THREAD, ICON_WORKTREE, ICON_CODE, ICON_SPLIT, ICON_EYE, ICON_FILTER, ICON_TERMINAL, ICON_FILES, ICON_GIT,
       ICON_CLEAR_RESULTS, ICON_EXPAND_ALL, ICON_BACK, ICON_FORWARD, ICON_SEARCH, ICON_MAXIMIZE, ICON_RESTORE, ICON_PANEL, ICON_PANEL_OPEN, ICON_FAST, ICON_LIST };
bool ui_icon_button(cui_ctx *ui, const char *id, int icon, float size, const char *tip);
bool ui_double_click(cui_ctx *ui, const char *what);   /* this click is the second on `what` within 0.35 s */
bool ui_file_previews(const char *path);          /* files.c: Markdown, shown as source, split or preview */
bool ui_file_markdown(const char *path);          /* files.c: a Markdown file (its tab starts as PREF_MD_MODE says) */
bool ui_icon_toggle(cui_ctx *ui, const char *id, int icon, float size, const char *tip, bool on);   /* on: pressed, in selected_inactive */

/* ---- tabs (tabs.c) ---- */
uint32_t ui_tab_uid(void);                           /* a new tab's own number (never reused): its canvas id */

void ui_tab_open_thread(int64_t thread);
void ui_tab_open_file(int64_t root, const char *path, bool preview);
void ui_tab_open_diff(int64_t thread, int64_t root);   /* a thread's turns; thread 0: the root's working tree */
void ui_tab_close(int i);
void ui_tab_activate(int i);

/* ---- the window's state across runs (session.c) ---- */

void ui_session_frame(cui_ctx *ui);              /* saves it when it changed, at most once a second */
void ui_session_flush(void);                     /* on quit */
size_t ui_drain_most(void);                      /* main.c: the most core events one frame applied (the drain's budget) */
double ui_frame_slowest(bool reset);             /* main.c: the longest frame build (seconds) since the last reset */
void ui_session_restore(const char *json);       /* EV_UI_STATE */
void ui_remote_page(cui_ctx *ui);                 /* views/remoteview.c (batch 9): the settings page "Devices & remote" */
void ui_envs_page(cui_ctx *ui);                   /* views/envview.c: "Devices & remote" › "Connections": the environments and platforms this computer keeps, managed */
void ui_envs_test(const char *rename_id, const char *name, const char *remove_id);   /* (self test) */
/* views/platfield.c: the platform's field; the config to use when one was chosen this frame (borrowed: used at once),
 * else NULL. offer_official: with nothing typed, the build's official platform offered */
const char *ui_platform_field(cui_ctx *ui, const char *id, char *buf, size_t cap, bool offer_official);
bool ui_platform_official(const char **name);    /* the build ships one (its name) */
void ui_platform_test_lookup(const char *id, const char *addr);   /* (self test) an address typed into that field, looked up */
int ui_login_callback_port(const char *url);    /* batch 9: a sign-in's way back to localhost: its port (0 none) */
int ui_qr_size(const char *text);                /* views/qr.c: the code's modules a side, its margin with them; 0: too long */
bool ui_qr(cui_ctx *ui, const char *id, const char *text, float side);
/* The tests do not disturb whoever uses this computer (docs/testing.md "不打扰人"): with YCODE_HIDDEN, and in a self test (but with YCODE_SELFTEST_SHOW, to look at one by hand), the window is
 * never on the screen, and what would leave it is only counted: it is not brought to the front, no page, file or dialog of the system's opens, no notification is posted. what: said in the
 * log (YCODE_HIDDEN a path: in that file too, with the self test it was); true: it was kept back, and is not to be done */
bool ui_off_screen(void);
bool ui_kept_back(const char *what);
void ui_open_url(const char *url);               /* batch 9: a link followed; a remote machine's localhost through a port here that leads to it (desk/rtools.c) */
bool ui_url_own_address(const char *url);        /* localhost, 127.…: of the machine it was written on */
void ui_add_project_path(const char *path);      /* actions.c: a folder chosen: its trust asked, then added */
void ui_env_test_menu_home(void);   /* views/envview.c, self test: the menu's "This computer" as clicked, mid-frame */
void ui_env_open_list(void);                     /* views/envview.c (batch 9): the environments to switch to */
void ui_env_connect_test(int how, bool open);    /* self test */
bool ui_env_connect_test_server(const char *id, bool go);   /* self test: a server of the list chosen in it */
void ui_env_open_connect(void);                  /* ... a new one by SSH */
void ui_env_dialogs(cui_ctx *ui);
const char *ui_env_label(char *out, size_t cap);   /* batch 9: the status bar's environment chooser: its text ("Local" on this computer) */
void ui_env_menu(cui_ctx *ui, const char *id, cui_rect anchor);   /* its menu, opened by id, upward from anchor */
void ui_env_banner_text(char *out, size_t cap);  /* the connecting strip's words */
/* the connecting card while the SSH host's build is on its way (docs/remote.md "主机的构建"): three steps (getting it here,
 * sending it, the host starting it), the one at (step 0..2), its bar (frac 0..1; -1 no bytes to count: a moving bar) */
typedef struct { char title[200], labels[3][64], detail[120]; int step; float frac; } ui_env_card;
bool ui_env_install_card(ui_env_card *c);   /* false: no build on its way (the plain strip) */
void ui_session_unhold(void);                    /* batch 9: the new environment's state restored, or it had none: saving again */
bool ui_session_held(void);                      /* ... not restored yet: what is opened now is covered by what comes back */
void ui_session_reset(void);                     /* batch 9: another environment current: tabs closed, the next state restored */
void ui_session_prefetch(void);                  /* main.c, before the window: the restored window's first data asked for */
int64_t ui_session_root(void);                   /* the root whose tabs and panes are live (model_current_root's, as of the last frame) */
bool ui_nav_back(void);                          /* the tab shown before, in whichever root: false none */
bool ui_nav_forward(void);
bool ui_nav_can_back(void);
bool ui_nav_can_forward(void);
ui_tab *ui_tab_active(void);
void ui_tabs_sync(void);                         /* once a frame, before the window is built */
void ui_tabs_renamed(int64_t root, const char *from, const char *to);   /* tabs follow a rename */
void ui_tabs_removed(int64_t root, const char *path);                    /* and close for what is gone */
void ui_tabs_strip(cui_ctx *ui, int leaf, float max_w);   /* a pane's tabs: in the main card's top bar, or over the pane; max_w <= 0 no limit */
bool ui_tabs_drop_hint(cui_vec2 m, cui_rect *out);   /* a tab dragged over the panes: where it would land */
cui_rect ui_tabs_rect(int i);                    /* where tab i was drawn last frame */
bool ui_tabs_test_ghost(void);   /* self test: a tab closed by its button, still narrowing */
cui_rect ui_tabs_test_more(int leaf);   /* self test: a pane's menu of every tab last frame (w 0: they all fit) */
cui_rect ui_tabs_test_lift(void);   /* self test: the dragged tab drawn at the pointer last frame (w 0: none) */

/* ---- search across the folder (searchview.c) ---- */

void ui_search_view(cui_ctx *ui);                /* the sidebar's search view */
void ui_search_focus(void);
void ui_search_test_filters(cui_ctx *ui, const char *include, const char *exclude, bool replace_open, bool details_open);   /* self test */
int ui_search_test_rows(void);
void ui_search_test_drop_first(void);
void ui_search_test_fold_first(void);
float ui_search_test_second_head(cui_ctx *ui);
void ui_search_tools(cui_ctx *ui, int64_t root);
void ui_git_tools(cui_ctx *ui, int64_t root);
void ui_git_test_repos(int *changed, int *clean, int *ntree);   /* self test */
void ui_git_test_trees(int *rows, int *unknown, int *more, int *external);   /* self test: the worktree rows (WTLIST) */
bool ui_composer_test_mention_first(char *out, size_t cap);
void ui_composer_test_where(void);   /* self test: the draft's "where it runs" menu opened (a thread's: its worktrees') */
const char *ui_composer_test_at(void);   /* self test: that chip's label as last built */
void ui_composer_test_back(int what);   /* self test: YC_WT_APPLY (with its changes) or YC_WT_UPDATE as from the worktree menu */
bool ui_git_test_ticked(const char *path);
int ui_git_test_nested_ticked(void);
int ui_git_test_untracked_ticked(void);
bool ui_git_test_diff_split(void);
/* T1: what a view drew last, cleared as a self-test scenario starts (a value left from the one before must not pass it) */
void ui_git_test_reset(void);
void ui_files_test_reset(void);
void ui_chat_test_reset(void);
void ui_git_test_skip(const char *path, bool skip);          /* self test */
void ui_git_test_commit(int64_t root, const char *message);      /* the Git view's buttons in the sidebar's header */   /* the search view's buttons in the sidebar's header: refresh, clear, collapse all */                      /* the query field, next frame */
void ui_search_test(cui_ctx *ui, const char *q); /* self test */
bool ui_search_test_open(void);
int ui_search_test_hits(int *files, bool *running);   /* self test: the hits so far */

/* ---- quick open (picker.c, fuzzy.c) ---- */

void ui_picker_open(cui_ctx *ui);                /* ⌘P */
void ui_picker_open_query(cui_ctx *ui, const char *q);   /* open with a query: ">" commands, "@" symbols, "*" bookmarks, "!" problems */
bool ui_picker_shown(void);
void ui_picker_note_opened(const char *path);
bool ui_branch_card_open(cui_ctx *ui);
void ui_branch_test_rects(cui_rect *card, cui_rect *list);   /* self test */
void ui_branch_test_open_groups(void);
int ui_branch_test_listed(int64_t root);   /* self test: its folder's branches listed, -1 while on their way */
void ui_branch_card(cui_ctx *ui, int64_t root, cui_rect anchor, bool clicked);   /* the status bar's branch card, over anchor */
void ui_branch_test_open(cui_ctx *ui);
int ui_picker_test_motion(float *opacity, float *scale);   /* self test */
void ui_picker_test_close(cui_ctx *ui);
int ui_picker_test_index(void);   /* self test: the file index's size */
bool ui_picker_test_has_keys(void);   /* a file opened: quick open lists it first */
void ui_picker(cui_ctx *ui, float width);        /* the card, in the main card's top layer */
void ui_picker_test_query(const char *q);
int ui_picker_test_hits(void);
int ui_picker_test_projects(int64_t *first);
void ui_picker_test_sel(int at);
void ui_picker_test_enter(void);   /* a line icon on a hover fill; true when clicked */
/* a row painted cut (rect: last frame's, inset: its band's from the row's ends) shows whole while
 * hovered: paint again on a card over its neighbours, need_w wide, growing in */
int ui_reveal_test(float *grown);   /* self test: frames that showed a cut row whole, and how much wider it was last */
void ui_reveal_frame(cui_ctx *ui);   /* once a frame, after the rows: draws the one shown whole */
void ui_reveal(cui_ctx *ui, const char *id, cui_rect row, float inset, float need_w, bool hovered, cui_paint_fn paint, const void *data, size_t size);

/* ---- actions (actions.c) ---- */

void ui_cmd(int kind, int64_t project, int64_t thread, const char *s1, const char *s2, int i1, int seq);
void ui_cmd_blob(int kind, int64_t project, int64_t thread, int seq, char *blob, size_t n);   /* blob handed over */
void ui_agent_account_add(const char *base, const char *name, const char *folder, bool instructions);   /* CMD_AGENT_ACCOUNT: an account added; instructions: Claude Code's global ones read there too */
void ui_provider_open(const char *id);          /* views/providerview.c: its dialog, for a new provider (NULL) or that one */
void ui_provider_dialog(cui_ctx *ui);
void ui_provider_quota_answer(int64_t seq, bool ok, const char *s1, const char *s2);   /* EV_QUOTA_TEST: the dialog's "Test" answered */
void ui_provider_test_quota(int source, const char *cred_a, const char *cred_b);         /* self test: the quota's source and credential */
int ui_provider_test_quota_run(char *out, size_t cap);   /* the dialog's "Test" pressed, then until answered: 0 waiting, 1 answered (out: what it shows), 2 failed */
void ui_accounts_page(cui_ctx *ui);            /* the settings' Accounts page: a card for each provider */
void ui_permissions_page(cui_ctx *ui);         /* the settings' Permissions page (permsview.c) */
bool ui_permissions_test_state(int *full, int *screen, int *access, char *owner, size_t cap);   /* self test: what it holds */
void ui_account_open(int cli);
/* the CLIs that can have accounts here (providerview.c): each one's card on the Accounts page, its choice in the add dialog.
 * The first two are there always, the others when they are installed (ui_account_cli_shown) */
#define UI_ACCOUNT_CLIS 4
typedef struct { const char *cli, *agent, *name, *folder; } ui_account_cli;   /* its row in the core's table, its built-in agent, its folder's name */
extern const ui_account_cli UI_ACCOUNT_CLI[UI_ACCOUNT_CLIS];
bool ui_account_cli_shown(int c);
void ui_account_pending_login(double now);
void ui_account_test_add(cui_ctx *ui, const char *base, const char *name, const char *folder, const char *how);   /* self test */     /* settingsview.c: an account just added logged in once it is listed */                 /* settingsview.c: "Add an account" for Claude Code (0) or Codex (1) */
void ui_provider_test_fill(const char *base, int cli, const char *name, const char *url, const char *key);   /* self test */
void ui_provider_test_fetch(void);
bool ui_provider_test_waiting(void);
int ui_provider_test_rows(void);
bool ui_provider_test_open(void);
void ui_provider_test_presets(void);
const char *ui_provider_test_status(void);
void ui_provider_test_tick(int n);
void ui_provider_test_add(const char *value);
void ui_provider_test_add_dialog(const char *value);
bool ui_file_row(cui_ctx *ui, const char *path, const char *query, bool selected);   /* picker.c: quick open's row of a file; clicked */
void ui_composer_test_agent_menu(void);             /* the composer's agent menu opened next frame */
void ui_thread_list_test_running(int64_t thread);   /* that thread's row drawn as running (0 none) */
int ui_threadlist_test_heads_running(void);   /* the project headers drawn running (folded over a running thread), the list's last build */
void ui_threadpage_test_fit(cui_rect *close, cui_rect *card);   /* C's panel: its close button and the card, last laid out */
cui_rect ui_threadpage_test_page(void);   /* C's page beside the panel, last laid out */
bool ui_pair_secret(const char *name, const char *value);   /* settingsview.c: a variable's value to hide in a form */
void ui_agent_test_edit(const char *id);            /* the Agents page's settings dialog of that agent (NULL: a new ACP one) */
void ui_agent_test_new(const char *name, const char *command, const char *driver, const char *args);   /* a custom agent saved ("acp", "claude", "codex") */
void ui_agent_test_switch(const char *id);          /* its switch flipped */   /* the add-a-model dialog open with that id typed */
void ui_provider_test_save(void);
void ui_agent_auth(const char *agent, int op, const char *arg, const char *key);   /* CMD_AGENT_AUTH (the Accounts page) */
void ui_fetch_provider_models(int64_t seq, const char *url, const char *key, const char *agent, const char *models_url);   /* CMD_PROVIDER_MODELS */
/* views/filepick.c: a file or a folder chosen, by the system's dialog or YCode's own (PREF_FILE_PICKER; a remote
 * environment always YCode's, over its core: RK_BROWSE). done gets the path and a, b (the caller's), now (the system's)
 * or a frame later (YCode's); not when cancelled. */
enum { UI_PICK_OPEN, UI_PICK_SAVE, UI_PICK_FOLDER };
typedef void (*ui_pick_fn)(const char *path, int64_t a, int64_t b);
typedef struct ui_pick_opts {
    int kind;                  /* UI_PICK_* */
    const char *title;
    const char *filter;        /* extensions, "png;jpg" (the system dialog's form); NULL all */
    const char *filter_name;   /* "Images" */
    const char *name;          /* SAVE: the name to start with */
    const char *start;         /* the folder to start in; NULL its home */
    const char *action;        /* the button's label; NULL "Open", "Save", "Choose" */
    bool here;                 /* the file is this computer's (an attachment): on a remote environment the system's dialog */
    int64_t a, b;
} ui_pick_opts;
void ui_pick(const ui_pick_opts *o, ui_pick_fn done);
void ui_pick_frame(cui_ctx *ui);                  /* view.c, every frame: YCode's picker while it is open */
bool ui_pick_open(void);
void ui_pick_close(void);
void ui_pick_test_path(const char *path);         /* self tests: the folder it shows */
int ui_pick_test_listed(void);                    /* ... the entries it lists (-1 not open), the files of them, the places */
int ui_pick_test_files(void);
int ui_pick_test_places(void);
bool ui_pick_test_replacing(void);                /* SAVE onto a file there: asked */
void ui_pick_test_entry(const char *name);        /* as that entry double-clicked (next frame) */
void ui_pick_test_confirm(void);                  /* as the button pressed (next frame) */
void ui_pick_test_replace(void);                  /* as "Replace" pressed */
void ui_add_project(void);                       /* folder picker, then the trust dialog */
void ui_new_thread(int64_t project, bool worktree);   /* the project's draft, shown: made when its first message is sent */
void ui_new_thread_in(int64_t project, const char *worktree_path);   /* the draft, in a worktree there already (NULL the folder) */
void ui_show_draft(int64_t project);
const char *ui_draft_title(const ui_thread *d);   /* "New thread"; the main conversation it will be; the list of work it shows */
void ui_session_follow(void);                              /* session.c: the window to the selection's root now */
ui_thread *ui_shown_thread(void);
void ui_open_project(int64_t project);                     /* ui_project_focus's thread, else its blank page */
void ui_project_arrived(const ui_project *p, bool fresh);
void ui_test_add_project(const char *path);                /* self test: a folder trusted and added, as by the dialog */  /* actions.c: EV_PROJECT taken in; one the person just opened is switched to (12-14) */
void ui_go_to_thread(int64_t thread);                     /* actions.c: its project current, it focused, the window in front (a notification) */
void ui_go_to_root(int64_t root);                         /* actions.c: a folder's project (or a thread on it) current, the window in front */
int64_t ui_project_focus(int64_t project);                /* actions.c: the thread a switch to it goes to, 0 its blank page (the workbench: an
                                                           * error not seen > waiting > to review > running > what it last showed) */
bool ui_thread_to_review(const ui_thread *t);              /* actions.c: "待验收": its last turn's end not looked at, idle */
bool ui_thread_error_new(const ui_thread *t);              /* actions.c: stopped on an error not looked at */
void ui_thread_list_test_open_project(int64_t project);    /* self test: the project's header as clicked */                          /* the selected thread, else the draft shown */
void ui_send_draft(ui_thread *d, const char *files_json);   /* the composer's send for a draft */
void ui_compact(ui_thread *t);
void ui_quit_all(void);                                      /* "Quit completely": the core and its agents end too */
void ui_import_open(void);                                   /* importview.c: the agents' own sessions, to import */
bool ui_import_is_open(void);
void ui_import_dialog(cui_ctx *ui);
void ui_delete_thread(ui_thread *t);        /* threadlist.c: at once, or (a worktree's thread) after a dialog */
void ui_delete_dialog(cui_ctx *ui);
void ui_delete_test_answer(bool with_worktree);   /* self test: the open dialog answered so */
void ui_delete_test_answer_branch(void);   /* self test: the dialog answered with its worktree and its branch */
bool ui_delete_test_open(void);
void ui_import_send(const char *file, const char *agent, const char *folder, const char *session);   /* CMD_IMPORT_THREAD */
int ui_import_test(bool go);
void ui_import_open_set(bool open);
int64_t ui_import_marked(const char *session);                                 /* self test: the sessions listed; go: the newest imported */
void ui_trust_then_import(const char *folder, const char *file, const char *agent, const char *session);   /* actions.c */
void ui_revert(ui_thread *t, int turn, bool keep_files);   /* back to after turn; its next message into the composer */
int ui_revert_kind(const ui_thread *t, int turn);
const char *ui_review_problems_text(const char *list);   /* lint step 3: a review's new problems, worded */
void ui_review_fix(ui_thread *t);   /* those into the thread's composer (not sent) */
int ui_started_running(const ui_thread *t, ui_thread **out, int cap);   /* G44: the threads it started still working */
void ui_stop_thread(ui_thread *t);           /* Stop: asked first when threads it started still work */
void ui_stop_children(const ui_thread *t);   /* those stopped */
void ui_started_list(cui_ctx *ui, const ui_thread *t);   /* those listed (dialogs) */
bool ui_test_stop_dialog(bool answer);       /* self test */
void ui_revert_test_info(int *since, bool *files);   /* self test: the revert dialog's A11 state */
void ui_revert_test_close(void);           /* YC_REVERT_NATIVE, YC_REVERT_FRESH (a new session, G28), 0 not */
void ui_composer_attach_json(ui_thread *t, const char *files_json);
char *ui_composer_files_json(const ui_thread *t);   /* its files as ui_composer_attach_json reads them, NULL none; malloc'd */
void ui_composer_add_quote(ui_thread *t, const char *text, int seq, int turn);   /* a passage of item seq (turn's) as a chip over the text */
char *ui_composer_outgoing(ui_thread *t);   /* what its message sends: its quotes (header and "> " lines), then the draft; malloc'd */
void ui_show_picture(const char *path);     /* an attached picture in a dialog (a chip clicked) */
void ui_picture_dialog(cui_ctx *ui);       /* that dialog, built once a frame */
void ui_composer_sent(ui_thread *t);        /* the message went: its files, placeholders and quotes cleared */
void ui_composer_test_history(ui_thread *t, int dir);
#define FOLD_HIDDEN_TEST 3                                    /* chat.c's FOLD_HIDDEN, for the self test */
bool ui_paste_submit(int seq, int64_t thread, int64_t project, unsigned char *raw, size_t n, int format);   /* U19: off the UI thread */
bool ui_upload_submit(int seq, int64_t thread, int64_t project, const char *path);   /* a local file for a remote core */
bool ui_open_fetched(int seq, const char *name, char *data, size_t n);   /* EV_FETCHED's bytes (handed over): written here, opened */
long ui_open_fetched_count(const char **last);                /* self test: opened so far, the last one's path */
void ui_upload_failed(int seq, bool too_large);               /* composer.c: said */
void ui_paste_drain(cui_ctx *ui);                            /* each frame: the pastes done */
long ui_paste_made(void);                                    /* (self test) */
void ui_paste_failed(int seq);                               /* composer.c */
void ui_thumb_named(int seq, const char *path);              /* the paste's file named by the core */
cui_texture ui_thumb(const char *path);                      /* an attached file's thumbnail, 0 none */
cui_rect ui_composer_test_rect(void);   /* self test: where the composer was last frame */
void ui_composer_test_chip_point(float *x, float *y);   /* self test: where the first attachment's chip is */
bool ui_composer_test_preview(const char **path);           /* self test: the attached picture shown (its path) */
void ui_composer_test_stash(ui_thread *t, bool put);       /* self test: Cmd+S, or the newest stash brought back */
int ui_composer_stashed(const ui_thread *t);               /* drafts stashed for this composer */
size_t ui_chat_test_quoted_len(const char *text);   /* self test: the bytes of the quotes a sent message starts with */
void ui_chat_test_quote(ui_thread *t, const char *sel);     /* self test: the selection quoted into the composer */
const char *ui_chat_test_selection(void);   /* self test: the conversation's selection (as the Quote keeps it) */
bool ui_chat_test_item_y(int64_t thread, int seq, float *y, float *h);   /* self test: an item's place last frame (screen y, height) */
bool ui_chat_test_quote_rects(cui_rect *text, cui_rect *button);   /* self test: the conversation's text in view; the floating Quote (false: not shown) */
bool ui_chat_test_to_end(cui_rect *r);   /* self test: the "to the latest" button over a conversation scrolled up was shown last frame, and where */
void ui_composer_test_paste_text(ui_thread *t, const char *text);   /* self test: long text pasted (to a file) */       /* self test: Up (-1) / Down (+1) in the composer */   /* composer.c: files (a JSON array of paths) attached */
void ui_composer_test_upload(ui_thread *t, const char *path);   /* self test: a local file as dropped (uploaded when remote) */
ui_thread *ui_thread_on_root(int64_t root);                 /* who a folder's work goes to: the shown thread on it, else the newest */                               /* the agent compacts its context (when it has /compact) */
void ui_create_thread(int64_t project, bool worktree);     /* a thread at once, with no message (self tests) */
void ui_tab_open_draft(int64_t root);
int ui_tabs_pseudo(cui_ctx *ui, const char *id, const char *title, bool active);   /* a tab not of M.tabs: 1 clicked, 2 closed */                      /* A: the draft's tab of the project whose folder root is */
float ui_tabs_pseudo_width(cui_ctx *ui, const char *title);   /* tabs.c: its width and the gap after it */
/* look/pictures.c: a picture of a folder (RK_IMAGE, decoded by the core) as a texture, its longer side at
 * most `side` pixels; w, h: its size in the file. Kept while drawn, within a budget */
enum { UI_PIC_LOADING = 0, UI_PIC_READY, UI_PIC_ERROR, UI_PIC_NONE /* (ui_diff_pictures: no such file on that side) */ };
typedef struct { int state; cui_texture tex; int w, h; const char *error; double since; } ui_picture;
ui_picture ui_picture_use(cui_ctx *ui, int64_t root, const char *path, int side, int prio);
/* a changed picture before [0] and after [1] (RK_DIFFIMAGE: id and n as RK_DIFFFILE's); false: on their way */
bool ui_diff_pictures(cui_ctx *ui, int64_t id, int n, const char *path, ui_picture out[2]);
ui_picture ui_project_picture(cui_ctx *ui, int64_t project, int side, int prio);   /* batch 14 D6: RK_PROJECT_ICON as a texture */
size_t ui_project_pictures_bytes(int *count);   /* their textures' pixels, how many (the metrics) */
void ui_pictures_frame(void);                 /* each frame, before the views */
size_t ui_pictures_bytes(int *count);         /* self test: the textures' pixels held, and how many */

/* text: len bytes (no NUL needed), valid this frame; key: its version (the editor's kit_editor_live_text,
 * or the file's copy), 0 when none is known (it is hashed then) */
/* follow: scrolled with the pane's editor (split view); root and path: the file's, its pictures' folder */
void ui_markdown_preview(cui_ctx *ui, const char *text, size_t len, uint64_t key, bool follow, int64_t root, const char *path);
/* editor/links.c: a link followed from a file (from: its path, "" the root): an URL to the browser, a path's file opened
 * (style: syntax/suggest.h YC_PATH_*, how it is looked for), #anchor and #L12 gone to; once a frame for one waiting */
void ui_open_link(cui_ctx *ui, int64_t root, const char *from, int style, bool bare, const char *target);
/* whether an inline code span of an answer names a file of the folder (its path or the end of one, a line after it): asked each
 * frame for each span in view, remembered until the folder's files change */
bool ui_link_is_file(cui_ctx *ui, int64_t root, const char *code, int len);
void ui_links_frame(cui_ctx *ui);
bool ui_link_anchor(int64_t root, const char *path, bool preview, char *anchor, size_t cap);   /* one waiting for this file */
int ui_link_line_anchor(const char *anchor);   /* "L12": 11; -1 not one */
int ui_links_test_pick(int open);
const char *ui_links_test_url(void);   /* self test: the URL followed last (not opened in a self test) */
void ui_links_test_counts(int *followed, int *missed);
/* editor/mdlive.c: the preview edited as it looks. Before the preview takes its text: whether that file's can be, its document
 * brought up to date once it is being edited, the keys that waited done */
void ui_mdlive_sync(cui_ctx *ui, int64_t root, const char *path, bool can);
/* editor/mdwrite.c: the commands that write Markdown in the active tab's document, the source's or the preview's. The order of
 * the lines' and of the table's is ybase's (YB_MD_PLAIN.., YB_MD_ROW_ABOVE..) */
enum { UI_MD_BOLD, UI_MD_ITALIC, UI_MD_CODE, UI_MD_STRIKE, UI_MD_LINK, UI_MD_IMAGE,
       UI_MD_PLAIN, UI_MD_H1, UI_MD_H2, UI_MD_H3, UI_MD_H4, UI_MD_H5, UI_MD_H6, UI_MD_QUOTE, UI_MD_BULLET, UI_MD_ORDERED, UI_MD_TASK,
       UI_MD_CODE_BLOCK, UI_MD_TABLE, UI_MD_RULE,
       UI_MD_ROW_ABOVE, UI_MD_ROW_BELOW, UI_MD_COL_LEFT, UI_MD_COL_RIGHT, UI_MD_DEL_ROW, UI_MD_DEL_COL, UI_MD_DEL_TABLE,
       UI_MD_ALIGN_NONE, UI_MD_ALIGN_LEFT, UI_MD_ALIGN_CENTER, UI_MD_ALIGN_RIGHT,
       UI_MD_NOTE, UI_MD_TIP, UI_MD_IMPORTANT, UI_MD_WARNING, UI_MD_CAUTION, UI_MD_DETAILS, UI_MD_FLOW, UI_MD_SEQUENCE, UI_MD_GANTT, UI_MD_DATE, UI_MD_COUNT };
bool ui_md_can(void);          /* the active tab is a Markdown document that can be written in now (a preview: it has the caret) */
bool ui_md_run(int cmd);       /* UI_MD_*: false: nothing to do there */
bool ui_md_marked(int cmd);    /* the selection has that mark (UI_MD_BOLD..STRIKE) */
bool ui_picture_submit(int seq, int64_t root, const char *md, unsigned char *raw, size_t n, int format);   /* look/thumbs.c: made PNG off the UI thread, to the core (CMD_PICTURE) */
void ui_md_pictured(int seq, const char *made);   /* editor/mdpaste.c: its answer; NULL: not kept */
void ui_mdpaste_test_clip(const char *html, const unsigned char *png, size_t n);   /* self test: the clipboard's, instead of the system's */
int ui_mdinsert_test(bool *toolbar, int mark, cui_rect *r);   /* self test: rows of the "/" list shown; the toolbar is, where its button `mark` is */
int ui_mdtools_test(int part, cui_rect *r);   /* self test: a button around a table or a code block (0 row, 1 column, 2 row menu, 3 column menu, 4 language; w 0: not shown); rows of the language list, 0 shut */
typedef struct { bool on, focused, fresh, seen; int waiting; size_t caret, anchor, len; float y; } ui_mdlive_state;
bool ui_mdlive_test(ui_mdlive_state *s);                         /* self test: false: its document is not open */
void ui_mdlive_test_start(size_t at);                            /* bench: the caret there, the keyboard to it */
void ui_mdlive_test_type(cui_ctx *ui, const char *s);
void ui_mdlive_test_keyboard(void);                              /* self test: the keys to it, when it has them */
void ui_mdlive_test_reset(void);                                 /* self test: only shown again */
bool ui_mdlive_test_where(cui_ctx *ui, size_t at, cui_rect *r);  /* self test: where an offset is drawn */
void ui_markdown_test_link(const char *href);                 /* the preview's next frame as if this link was clicked */
int ui_markdown_test_flashed(void);                           /* the section scrolled to and flashing, -1 none */
int ui_markdown_test_pictures(void);   /* self test: pictures held as textures */
int ui_markdown_test_inline_pictures(void);   /* self test: pictures drawn among words last frame (F10) */
int ui_markdown_test_sync(double *editor_line, float *preview_y, double *line_there);   /* self test: times one side was set from the other */
void ui_markdown_test_jump(float y);   /* self test: the preview moved to y, not by the sync */
bool ui_markdown_test_hovered(cui_ctx *ui);   /* self test: a link of the conversation under the pointer, last frame (views/mdtext.c) */
int ui_markdown_test_defs(void);   /* self test: the preview's definition lines */
int ui_markdown_test_toc(bool *open, bool *pinned, int *headings);   /* self test */
void ui_markdown_test_pin(bool on);
cui_rect ui_markdown_test_bars(void);
int64_t ui_term_root(void);                       /* whose terminals the panel shows: the folder the window is on */
void ui_term_panel(cui_ctx *ui, int64_t root, float height);
float ui_term_panel_height(float available);   /* the user's height within the window, maximized or not */
bool ui_term_panel_maximized(void);
int ui_term_active_slot(int64_t root);
void ui_term_panel_focus(int64_t root);
bool ui_term_open_at(int64_t root, int64_t at, const char *name);   /* a new terminal in root's panel, started in another root of its project (an attached worktree, a project group's member), 0 its own; name NULL: that folder's */
bool ui_term_open_server(int64_t root, const char *id, const char *name);   /* a server's terminal in a new tab, shown (plan 22) */
void ui_term_reclaim(void);                       /* after a thread or project went: the panels of folders no one is on */
void ui_term_closed(int64_t root, int slot);      /* another window closed that terminal (EV_TERM_EXIT i2): its tab goes */
void ui_term_run_configs_edited(int64_t root);   /* EV_RUN_CONFIGS: .ycode/run.json is there, opened in a tab */
char *ui_term_approvals(void);                    /* the run configurations agreed to, for the session */
void ui_term_approvals_load(const char *text);
int ui_term_test_split(int64_t root);           /* self test: panes in the tab in front after a split */
int ui_term_test_runs(int64_t root);            /* run configurations known, -1 none asked */
bool ui_term_test_run(int64_t root, const char *name);   /* true: it asks first */
void ui_term_test_approve(void);
int ui_term_test_run_tab(int64_t root, const char *name);
int ui_term_test_add(int64_t root);             /* self test */
int ui_term_test_tabs(int64_t root);
void ui_term_test_close_active(int64_t root);
bool ui_term_test_has_slot(int64_t root, int slot);   /* a tab (or pane) of the panel shows that slot */
void ui_term_test_activate(int64_t root, int slot);   /* its tab in front */
void ui_term_test_close_slot(int64_t root, int slot); /* as its tab's close button */
void ui_term_test_click_close(void);
void ui_term_test_close_pane(void);   /* self test: the last pane closed by its bar's ×, its canvas already built that frame */
bool ui_term_test_fits(cui_ctx *ui);      /* self test: the header holds its tabs and buttons */
void ui_term_test_menu(bool open);      /* self test: the menu beside "+", and where its i-th member's row is (the first 4) */
cui_rect ui_term_test_menu_item(int i);
void ui_term_test_anew(int64_t root);   /* self test: the panel as a window just opened has it */
int64_t ui_term_test_place(int64_t root, int slot, char *title, size_t cap);   /* self test: the root its shells start in, its tab's name; -1 no such tab */
int ui_term_test_panes(int64_t root);   /* panes in the tab in front */
void ui_term_test_maximize(bool on);
unsigned long ui_term_test_resizes(void);   /* grid resizes so far, every terminal's (they wait for a size to hold) */   /* self test: the active tab closed as its button does */
float ui_term_test_split_y(cui_ctx *ui, float *height);
int ui_term_test_squeezed(void);   /* self test: frames drawn half way to or from maximized since the last call */
float ui_term_test_squeeze_span(void);   /* self test: how far the terminal's top moved on those frames */
void ui_ask_discard(int64_t root, const char *path, bool untracked);   /* the Git view's Discard, confirmed first */
void ui_select_thread(int64_t thread);
void ui_load_changes(ui_thread *t, int turn);    /* asks the core; turn 0 = working tree (the thread's folder's) */
void ui_load_root_changes(int64_t root);         /* a folder's working tree, with no thread */
void ui_load_turn_folder(ui_thread *t, int turn, int64_t row);   /* a turn's in another folder it changed (views/turnsview.c); row 0: its own */
void ui_load_tree_changes(ui_thread *t, const ui_tree *w);   /* an attached worktree's, all since it began (ui/trees.h) */
void ui_show_changes(ui_thread *t, int turn);    /* the sidebar's Git view, with those changes */
void ui_toggle_changes(ui_thread *t);
void ui_toggle_threads(void);
bool ui_term_in_panel(void);                     /* threadpage.c: C, with the terminals a tab of the panel (PREF_TERM_PLACE) */
bool ui_term_shown(void);                        /* the terminals show: A's card, C's panel tab */
void ui_term_show(bool on);
/* the request a thread waits on (EV_SUMMARY's copy of it): its options, allow once first (role
 * UI_ASK_ALLOW), a reject second (UI_ASK_REJECT) when there is one, the rest after; and answering it */
enum { UI_ASK_ALLOW, UI_ASK_REJECT, UI_ASK_OTHER };
typedef struct { char id[192], name[176]; int role; } ui_ask_option;   /* (id: "answer:" and a question's label, 160 bytes at most) */
#define UI_ASK_OPTIONS 8
int ui_ask_options(const ui_thread *t, ui_ask_option *out, int cap);
void ui_seen_test(int looking);   /* view.c, self test: 1 the window as in front for CMD_THREAD_SEEN and the review accepted by looking, 0 as not, -1 as it is */
void ui_ask_answer(ui_thread *t, const char *option);
bool ui_ask_is_form(const ui_thread *t);   /* the request asks questions (proto/msg.h YC_QUESTIONS_KEY): a form, not options */
void ui_ask_said(const char *title, char *out, size_t cap);    /* a request's own title for the eye: "linear · create_issue" */
void ui_ask_title(const ui_thread *t, char *out, size_t cap);   /* the request in a line, in the interface's words where there are some */
void ui_ask_body(cui_ctx *ui, ui_thread *t, void (*open)(int64_t thread));   /* views/askbody.c: the request answered in a card where its conversation is not in front: what, its words cut, its options; open: that conversation */
bool ui_own_ask_short(const ui_thread *t, char *out, size_t cap);   /* views/ownask.c: a call of ycode's own tools in a line; false: not one */
bool ui_own_ask_plain(const ui_thread *t);   /* that line says all of it */
char *ui_own_ask_words(const ui_thread *t);  /* its arguments in words, a line each; NULL: not one */
int ui_own_ask_test(const char **words);     /* self test: the rows the card drew, "label=value|" */
bool ui_ask_is_srv(const ui_thread *t);    /* plan 22: to do something on a server (YC_SRV_ASK_KEY): views/srvask.c in the card */
char *ui_ask_words(const ui_thread *t);    /* its detail in plain words (a tip, a notification); malloc'd, NULL none */
bool ui_ask_whole(const ui_thread *t);     /* its title says all of it: may be answered away from the card */
const char *ui_srvask_kind(const ui_thread *t);   /* what kind of thing: a command, a file sent, fetched, a folder listed */
void ui_srvfile_size(char *out, size_t cap, double n);   /* 1.5 MB (views/srvask.c) */
void ui_srvask_head(cui_ctx *ui, const ui_thread *t);   /* views/srvask.c: which server, whose login, as root */
void ui_srvask_body(cui_ctx *ui, const ui_thread *t);   /* the agent's reason, the folder, the command whole */
/* views/question.c: the request's questions as a form in the composer's place (chosen, typed, answered from the keys) */
void ui_question_card(cui_ctx *ui, ui_thread *t, bool focused);
int ui_question_test_answered(void);                     /* self test: forms answered */
const char *ui_question_test_last(void);                 /* self test: the last answer sent ("answers:{...}") */
int ui_question_test_at(cui_rect *card);                 /* self test: the question the card shows (-1 none), the card's rect */
void ui_question_test_type(const ui_thread *t, const char *text);   /* self test: one's own answer to the question shown */
/* chat.c's, shared with the question card: a button with the key that does the same; when a card first showed (its fade);
 * the most a request card's body may be before it scrolls */
double ui_chat_first_shown(int64_t key, double now);
float ui_ask_body_most(const ui_thread *t);                   /* ⌘0: the threads panel */
void ui_toggle_terminal(int64_t root);
void ui_confirm_remove_project(int64_t project);
bool ui_project_dialog_open(void);   /* actions.c: a project's removal or a tile's name asked (the bottom Dock stays) */
void ui_confirm_revert(ui_thread *t, int turn);   /* back to just after `turn` */
void ui_start_rename(ui_thread *t);
void ui_start_tile_label(int64_t project);   /* actions.c: a Dock tile named (12-10) */
void ui_dialogs(cui_ctx *ui);                    /* the dialogs, once per frame */

/* ---- a resource not here yet (reswait.c) ---- */

/* True: nothing of it to draw, and what stands for it is drawn (placeholders of rows x row_h as kit_skeleton, or the error
 * and "try again"); false: its data is here (r->blob or r->data), an old one while it is asked again or after an error.
 * Every view of a resource uses it: no kit_skeleton of its own for one (tests/run.sh) */
struct ui_res;
bool ui_res_wait(cui_ctx *ui, const struct ui_res *r, const char *id, int rows, float row_h, float indent);
bool ui_res_failed(cui_ctx *ui, const struct ui_res *r, const char *id);   /* the error's part alone: true when it drew one (a view with placeholders of its own shape) */
void ui_res_test_again(void);   /* reswait.c, self test: "try again" pressed on the next error drawn */
int ui_res_test_failed(cui_ctx *ui);   /* self test: the errors on screen */

/* ---- parts ---- */

void ui_ide_main(cui_ctx *ui);   /* view.c: A's main card, the active tab and quick open over it */
void ui_conversation(cui_ctx *ui);
/* self test: last frame's scroll anchor (its seq, its top on screen) and how many items were built, had
 * their content, and had no measured height */
char ui_chat_test_drew(void);
int ui_files_test_ignored(const char *path);   /* self test: path in the tree ignored by git (1), not (0), not listed yet (-1) */
int ui_files_test_more(const char *path, int *listed);   /* self test (B6): a folder's count past the limit (-1 not here yet) */
char ui_files_test_drew(void);   /* self test: the file tab, the same letters */
bool ui_chrome_test_git_dot(void);   /* self test: the Git view's dot drawn last frame */   /* self test: h held, e empty, s placeholders, c content */
bool ui_chat_test_view(int *anchor_seq, float *anchor_y, int *built, int *loaded, int *estimated);
void ui_chat_test_scroll(float y);             /* the chat scrolled to y (its own scope: panes push ids) */
cui_scroll_info ui_chat_test_scroll_info(void);   /* the chat's scroll, last frame */
void ui_conversation_of(cui_ctx *ui, ui_thread *t, bool focused);
void ui_composer(cui_ctx *ui, ui_thread *t);
void ui_git_view(cui_ctx *ui);                   /* the sidebar's Git view (gitview.c) */
/* annotate.c: notes on a diff (thread 0: the folder's working tree) */
void ui_notes_button(cui_ctx *ui, int64_t thread, int64_t root, const ui_diff_file *f, const ui_diff_text *x, int change, bool any);
void ui_notes_bar(cui_ctx *ui, int64_t thread, int64_t root);
int ui_notes_count(int64_t thread, int64_t root);
int ui_notes_go_change(void);
int ui_notes_inline(int64_t thread, int64_t root, const char *path, cui_diff_note *out, int cap);   /* F8: for the diff view */
void ui_notes_save(void *doc, void *obj);       /* F8: into the session's JSON (yyjson_mut_doc, its object) */
void ui_notes_load(void *val);                  /* and back (a yyjson_val array) */
/* the folds a view keeps across runs (session.c "folds"): pointers to its flags, at most cap, in a fixed order */
bool ui_thread_waits(const ui_thread *t);   /* actions.c: for the person: a request of its own, or of one it drives; something of the list of work it keeps (as projsum.c counts) */
int ui_thread_list_folds(bool **out, int cap);  /* waiting, pinned, snoozed, archived */
int ui_git_folds(bool **out, int cap);          /* the Git view's groups */
int ui_branch_folds(bool **out, int cap);       /* the branch card's Local, Remote, Tags */
void ui_notes_test(int64_t thread, int64_t root, int *total, int *sent, int *resolvable_n);   /* self test */
void ui_notes_test_resolve(int64_t thread, int64_t root);                    /* a note clicked: its change for the diff to select, -1 none */
void ui_notes_test_add(const char *text);        /* self test: a note on the selected change */
void ui_notes_test_send(void);                   /* self test: as "Send to the agent" */
void ui_git_open_file(int i);                     /* changed file i, in the diff tab */
void ui_diff_tab(cui_ctx *ui);                   /* the diff tab's content */
void ui_files_panel(cui_ctx *ui, float width);
void ui_files_tree(cui_ctx *ui);                  /* the sidebar's files view */
void ui_files_expand(int64_t root, const char *path);
int ui_badge_color(const ui_project *pr);        /* sidebar.c: Winc's color for the project's badge */
void ui_files_new(int64_t root, bool dir);       /* a name field in the tree for a new file or folder */
void ui_files_op_done(int64_t root, int op, bool ok, const char *path, const char *error, const char *from);   /* EV_FILE_OP (from: a move's old path) */
bool ui_files_drop_here(cui_ctx *ui);   /* files dropped this frame on the file tree (it takes them, not the composer) */
void ui_files_test_click(cui_ctx *ui, const char *path, int mods);   /* self test: a click on a row with these modifiers */
int ui_files_test_selected(const char ***paths);
void ui_files_test_drop(int64_t root, const char *press, const char *folder, bool copy);
int ui_files_test_drops(void);
void ui_files_locate(int64_t root);
void ui_files_test_new(int64_t root, const char *folder, const char *name);
void ui_files_test_rename(int64_t root, const char *from, const char *to);
void ui_files_test_trash(int64_t root, const char *path);
int ui_files_test_sticky(const char **top);
bool ui_files_test_cut_row(cui_ctx *ui, float *x, float *y);   /* self test: a tree row half under the Outline header */
void ui_files_test_hovers(int *rows, bool *head);
float ui_files_test_fold(const char *path);
void ui_files_test_toggle(int64_t root, const char *path);   /* self test: a folder's opening, 0..1, last frame */
int ui_files_test_open(void);
void ui_files_refresh(void);                    /* the tree's folders asked again */
bool ui_files_test_listed(void);                /* self test: the tree's root is listed */
bool ui_files_test_has(const char *path);       /* self test: the tree lists path */
bool ui_files_test_row_point(const char *path, float *x, float *y);   /* self test: where a path's tree row is */                                 /* self test: folders open in the tree */            /* self test: tree rows and the header painted hovered */
void ui_files_test_scroll(cui_ctx *ui, float y);              /* the file shown: its folders opened, scrolled to */   /* opens a folder of the tree (self test) */
void ui_files_open(int64_t root, const char *path); /* reads the file into the preview */
void ui_file_view(cui_ctx *ui);                   /* the previewed file, filling its tab */
void ui_editor_host_install(void);   /* editor/edhost.c: what ycode gives YKit's editor (main.c, at start) */
void ui_editor_view(cui_ctx *ui, int64_t root);   /* the previewed text in the editor (edhost.c, over kit_editor_view) */
/* the status bar's document items; false when no text is shown */

/* the shortcut table (keys.c): what menus, the command palette and tooltips show */
enum { UI_K_NONE = 0, UI_K_NEW_THREAD, UI_K_GO_TO_FILE, UI_K_COMMANDS, UI_K_FIND_IN_FILES, UI_K_TERMINAL, UI_K_SPLIT, UI_K_CLOSE_TAB,
       UI_K_THREADS, UI_K_VIEW_FILES, UI_K_VIEW_SEARCH, UI_K_VIEW_GIT, UI_K_CHANGES, UI_K_FILES_BESIDE, UI_K_COMMIT,
       UI_K_SAVE, UI_K_FIND, UI_K_REPLACE, UI_K_COMMENT, UI_K_FOLD, UI_K_UNFOLD, UI_K_DEFINITION, UI_K_USAGES,
       UI_K_SELECT_NEXT, UI_K_BOOKMARK, UI_K_BOOKMARKS, UI_K_FORMAT, UI_K_CUT, UI_K_COPY, UI_K_PASTE, UI_K_COPY_REFERENCE,
       UI_K_UNDO, UI_K_REDO, UI_K_SELECT_ALL, UI_K_SETTINGS, UI_K_BACK, UI_K_FORWARD, UI_K_NEXT_PROBLEM, UI_K_PREV_PROBLEM, UI_K_RENAME,
       UI_K_SUGGEST, UI_K_BLOCK_COMMENT,
       UI_K_DOCK, UI_K_NEXT_WAITING, UI_K_PROJECT_1, UI_K_PROJECT_2, UI_K_PROJECT_3, UI_K_PROJECT_4, UI_K_PROJECT_5,   /* batch 14 (dock.c) */
       UI_K_PROJECT_6, UI_K_PROJECT_7, UI_K_PROJECT_8, UI_K_PROJECT_9,
       UI_K_ZOOM_IN, UI_K_ZOOM_OUT, UI_K_ZOOM_RESET,   /* the interface's size (PREF_UI_ZOOM) */
       UI_K_TRANSLATE_SEL,   /* the selection translated (translation-select.md SL1: the conversation, the editor, a terminal) */
       UI_K_DESK,            /* plan 19: the remote desktop's page and back (ui/desk/deskui.c) */
       UI_K_MD_BOLD, UI_K_MD_ITALIC, UI_K_MD_CODE, UI_K_MD_STRIKE, UI_K_MD_LINK,   /* plan 24: in the Markdown preview (editor/mdwrite.c) */
       UI_K_LAST_PROJECT,    /* batch 23: the project before this one (spaces.c) */
       UI_K_COUNT };
const char *ui_keys(int k);                      /* "⇧⌘P" (macOS) or "Ctrl+Shift+P"; NULL for none (UI_K_NONE) */
const char *ui_tip(const char *label, int k);    /* "label  keys", for a tooltip */
const char *ui_key_name(int k);                  /* what the shortcut does, in the current language; NULL none */
/* F4: the binding in force (the person's, else the default) */
cui_key_combo ui_key_combo(int k);
bool ui_key(cui_ctx *ui, int k);                 /* its binding pressed this frame (a view's shortcut); never while recording */
int ui_key_match(int mods, cui_key key, const int *among, int n);   /* the command of among bound to it (the editor's keys), UI_K_NONE */
int ui_key_conflict(int k);                      /* another of its scope with the same binding, UI_K_NONE none */
bool ui_key_is_own(int k);                       /* the person chose it */
void ui_key_set(int k, cui_key_combo c, bool reset);   /* chosen (CUI_KEY_NONE: none), or back to the default; saved */
void ui_key_text(cui_key_combo c, char *out, size_t cap);   /* "cmd+shift+n" */
bool ui_key_parse(const char *s, cui_key_combo *out);
void ui_keys_load(const char *json, size_t n);   /* settings.c: "keys.bindings" */
void ui_keys_recording(bool on);                 /* the settings' recorder has the keyboard */
bool ui_key_capture(cui_ctx *ui, cui_key_combo *out, bool *cancel);
void ui_settings_test_theme_menu(bool dark);   /* settingsview.c, self test: that look's theme menu opened */
int ui_settings_test_conflicts(void);            /* settingsview.c, self test: rows in conflict */   /* the combination pressed this frame (the recorder) */
int ui_chat_test_bg_output(void);   /* self test (F5): the open background task's output bytes, -1 none */
int ui_chat_test_bg_command(void);  /* self test: the opened background task's command bytes shown last, -1 none */
const char *ui_chat_test_bg_command_text(void);   /* and its start ("$ " and the command) */
void ui_chat_test_bg_open(int64_t thread, const char *id);
void ui_chat_test_find(const char *q);   /* self test (F3): the conversation's ⌘F with this query */
int ui_chat_test_find_hits(int *cur);
void ui_chat_test_find_next(void);
int ui_thread_list_test_content(void);    /* self test (F3): the search's rows found in conversations */
void ui_thread_list_test_open_hit(void);   /* the first opened as if clicked */
void ui_sidebar_test_project_menu(void);   /* self test */
void ui_set_theme_mode(cui_ctx *ui, int mode);   /* sidebar.c: 0 light, 1 dark, 2 the system's */
extern int ui_theme_mode;
/* the document's text as it is now (unsaved edits too), open in a pane or parked: flattened once per
 * change and kept; key changes with it. NULL: no document for the file (or one too large, mapped) */
void ui_editor_view_idle(cui_ctx *ui, const ui_tab *tab);   /* a pane without the focus: the file it last showed, as it was */

/* panes.c: the main card's split tree; one editor slot per leaf */
#define YC_PANES 4
int ui_panes_count(void);
int ui_pane_focused(void);
int ui_pane_tab(int leaf);                      /* the tab the leaf shows, -1 none */
void ui_pane_show(int tab);
bool ui_pane_in_top_row(int leaf);
int ui_panes_top_row(int *leaves, float *shares);
int ui_pane_split(int leaf, int side, int tab);  /* side 0 right, 1 below, 2 left, 3 above */
void ui_pane_move(int tab, int leaf);
void ui_panes_prune(void);
void ui_panes_save(char *out, size_t cap);
void ui_panes_load(const char *text);
void ui_panes_draw(cui_ctx *ui, void (*leaf_fn)(cui_ctx *, int));
cui_rect ui_pane_rect(int leaf);
int ui_pane_at(cui_vec2 m, int *side);
void ui_split_active(void);
/* bench.c: the performance budgets (YCODE_BENCH) */
void ui_bench_frame_done(double seconds);
bool ui_bench_step(cui_ctx *ui);
void ui_waker_start(void);        /* waker.c: before yc_core_start(ui_waker) */
void ui_waker(void);               /* any thread: the core has events */
void ui_waker_frame(bool in_front, bool seen);   /* the window has the focus; can be seen */
void ui_waker_stop(void);
int ui_waker_test_held(void);      /* self test: wakes put off so far */
bool ui_bench_quiet(void);   /* bench unfocused: the self test asks for no frames of its own now */
long ui_diff_lex_runs(void);   /* diffs colored on the UI's own thread (model.c, U11) */
bool ui_bench_restore(cui_ctx *ui, double started);   /* YCODE_BENCH=restore, each frame: true when it reported */
void ui_bench_file_opened(double at);
/* codeblock.c: a code block in the conversation (fold: lines shown before "Show all", 0 all) */
void ui_code_view(cui_ctx *ui, const char *id, const char *lang, const char *code, int len, int fold);
int ui_code_test_wide(cui_rect *view, float *x);   /* self test: blocks drawn wider than their view since asked (then 0), the last one's view and sideways offset */
bool ui_markdown_code(cui_ctx *ui, void *user, const char *lang, const char *code, int len, int index);   /* cui_markdown's code_block */
/* views/mdtext.c: the conversation's Markdown, its links followed in root's folder (0: only URLs); live: still arriving */
void ui_markdown_text(cui_ctx *ui, const char *id, const char *text, int64_t root, bool live);
const cui_markdown_opts *ui_markdown_opts(cui_ctx *ui, int64_t root, bool live);   /* its options (frame memory), for a card */
void ui_markdown_follow(cui_ctx *ui, int64_t root, const char *link);              /* a link of it clicked; NULL none */
/* views/update.c: the in-app update (RK_UPDATE): its dialogs over the window, its section of the About page */
void ui_update_frame(cui_ctx *ui);
void ui_update_about(cui_ctx *ui);
void ui_update_test_state(char *state, size_t ns, char *version, size_t nv);
bool ui_update_test_dialog(void);
/* views/whatsnew.c: "What's new", the changelog this build carries; a toast the first start after an update */
void ui_whatsnew_frame(cui_ctx *ui);
void ui_whatsnew_open(void);
void ui_whatsnew_test_seen(const char *seen);
void ui_whatsnew_test_state(int *toast, bool *open, int *shown, int *marked);
/* views/translate.c (docs/design/agent/translation.md TR6) */
void ui_reply_actions(cui_ctx *ui, ui_thread *t, ui_item *it, const char *text);   /* under a finished reply */
const char *ui_translate_lang(void);   /* translation.language, else the interface's ("zh-CN") */
const char *ui_translate_lang_label(const char *tag);   /* the language as people read it ("简体中文"), else the tag */
void ui_translate_kinds(void);         /* RK_TRANSLATION(S), RK_TEXT_TRANSLATION decoded (once) */
enum { UI_TRS_NONE, UI_TRS_WAITING, UI_TRS_RUNNING, UI_TRS_DONE, UI_TRS_ERROR };
typedef struct { int state; const char *text, *error, *model, *agent; bool cut; } ui_translation;   /* borrowed: used at once */
struct ui_res;
bool ui_translation_fields(const struct ui_res *r, ui_translation *out);   /* false: not here yet */
/* views/seltr.c (translation-select.md): a selection translated in a popover beside it. anchor: where it ends (window
 * coordinates); text copied (cut at YC_SELTR_IN). One at a time: a new one ends the one before */
void ui_seltr_open(cui_ctx *ui, const char *text, size_t n, cui_rect anchor);
void ui_seltr_frame(cui_ctx *ui);      /* view.c, each frame: the popover */
bool ui_seltr_is_open(void);
int ui_seltr_test_state(const char **text, bool *confirm);   /* self test: UI_TRS_*, -1 closed; the text shown; asking first */
void ui_seltr_test_confirm(bool yes);  /* self test: the first-use question answered */
void ui_seltr_test_close(cui_ctx *ui); /* self test: as Esc */
/* under a message of the person's translated before it was sent (translation-send.md TS8): how it went, the text sent */
void ui_sent_translation(cui_ctx *ui, ui_thread *t, const ui_item *it);
bool ui_sent_translating(const ui_thread *t);   /* its last message is being translated before it goes */
int ui_sent_test_state(const ui_thread *t, const ui_item *it, const char **text);   /* self test: YC_SEND_*, -1 none */
void ui_translate_test_open(int64_t thread, int seq, bool open);
void ui_translate_test_stop(int64_t thread, int seq);
int ui_translate_test_state(int64_t thread, int seq, const char **text);   /* KIT_TR_*, its text */
/* views/toolview.c: a tool's detail (its item's, core/agent/tooldetail.h). The summary's strings point into a parse
 * kept for the item's version: use them this frame. False: the item has none */
typedef struct {
    const char *about, *line;      /* the agent's words for it; the command */
    bool exit_known, interrupted;
    int exit;
    long ms;                       /* -1 not known */
    int files, diffs, added, removed;
    const char *read_path;         /* a read: its file, from its first line (1 based; 0 not said), lines of total (0 not said) */
    long read_from, read_lines, read_total;
    const char *pattern, *search_in; /* a search: what for, where; found its files (-1 not said) */
    long found;
    const char *url, *query;       /* a fetch: its url or a web search's query, its status (0 not said) */
    int code;
} ui_tool_summary;
bool ui_tool_sum(const ui_thread *t, const ui_item *it, ui_tool_summary *s);
/* its card opened: the command whole, each file's diff (false: nothing to draw from it, draw the raw input). *output_too:
 * the tool's own output goes under it too (not under an edit's diff, unless it failed) */
bool ui_tool_body(cui_ctx *ui, const ui_thread *t, const ui_item *it, bool *output_too);
bool ui_tool_ask_body(cui_ctx *ui, const ui_thread *t, const ui_item *it);   /* the approval card's: the command or the diffs */
/* a tool's input as rows of name and value (an MCP tool's arguments), when it is a JSON object; false otherwise */
bool ui_tool_input(cui_ctx *ui, const ui_thread *t, const ui_item *it);
long ui_tool_test_parses(void);
void ui_tool_test_counts(int *cmds, int *diffs, int *asks);                  /* self test: bodies drawn from a detail, so far */
void ui_tool_test_more(int *reads, int *searches, int *fetches, int *inputs); /* self test: and these */
float ui_tool_test_cmd_width(void);                                          /* self test: the widest command block laid out */
void ui_chat_test_open_tools(bool on);   /* self test: every tool row open */
int ui_chat_test_live_tails(void);       /* self test: frames a running command's last lines were drawn in */
const char *ui_chat_test_detail_row(void);   /* self test: the last row whose words came from its detail */
/* views/diagram.c: a ```mermaid diagram drawn (false: a kind not drawn, or it does not parse: the block stays code);
 * max_w 0: the width there is */
bool ui_mermaid_view(cui_ctx *ui, const char *id, const char *code, int len, float max_w);
void ui_diagrams_frame(void);   /* each frame, before the views */
int ui_diagrams_test(int *boxes);   /* self test: diagrams drawn last frame, the boxes of the largest */
const cui_syntax_span *ui_code_spans(const char *lang, const char *code, int len, int *count);
void ui_search_replace_all(int64_t root);                     /* searchview.c */
void ui_search_replaced(const yc_msg *m);                     /* EV_REPLACED */
int ui_search_test_replaced(void);
void ui_search_test_replace(int64_t root, const char *repl);
bool ui_git_test_stage(int i, bool staged);   /* gitview.c, self test */
int ui_git_test_pictures(kit_compare **c);   /* self test: the sides of a changed picture drawn last frame (1 before, 2 after), 4 said to be no text; its state */
void ui_git_test_pick(int pick, float *seen_min, bool *mixed);   /* self test: show a partly staged file's other part (-1 only report); how faint its diff got since, whether the file was shown partly staged */
void ui_tabs_test_pick(int i);                 /* tabs.c, self test: the tab as clicked in its strip */
cui_rect ui_chrome_test_env_rect(void);       /* chrome.c, self test: the status bar's environment part, last frame */
bool ui_chrome_test_env_card(void);            /* ... its hover card built last frame */
bool ui_chrome_test_status_file(void);         /* chrome.c, self test: the status bar had a file's items last frame */
bool ui_git_test_review(bool *revert_shown);   /* the review bar was built last frame; with Undo this turn */
void ui_git_test_review_click(int which);      /* 0 Accept, 1 Undo, 2 Continue, as a click next frame */
int ui_git_test_review_wt(void);   /* self test: the review bar's worktree buttons (1 apply, 2 the merge's) */
void ui_git_test_tree_open(int row);   /* self test: a worktree row's "Open" pressed */
void ui_git_test_tree_back(int row, int what);   /* self test: a worktree row's menu: YC_WT_APPLY / _UPDATE */
bool ui_git_test_tree_open_shown(void);
void ui_git_test_tree_hover(int row);   /* self test: this row drawn hovered (-1: none) */
int ui_git_test_tree_row(const char *path);
const char *ui_git_test_tree_path(int row);
void ui_palette_open(cui_ctx *ui);   /* picker.c: ⇧⌘P, the picker on its commands */
void ui_menubar_frame(cui_ctx *ui);   /* picker.c: the commands as macOS menus (L7), a pick run; each frame */
unsigned ui_chat_test_card_frames(void);                 /* chat.c, self test: frames the request card was built in */
void ui_chat_test_ask_card(cui_ctx *ui, ui_thread *t);   /* chat.c, self test: a request's card drawn for that thread */
void ui_chat_test_card_fit(cui_rect *card, cui_rect *area, cui_rect *body);   /* chat.c, self test: the request card, the conversation's area, the card's scrolled body (last laid out) */
int ui_chat_test_asks_answered(void);                    /* requests answered from the card */
const char *ui_chat_test_group(int *built);             /* the last tool run's row as built; runs built last frame */
const char *ui_chat_test_idle(void);
int ui_chat_test_background(void);                         /* background tasks listed when the list was last open */
int ui_chat_test_background_timed(void);                   /* of them, those showing how long they have run */
int ui_chat_test_background_limited(void);                 /* ... and their time limit */
int ui_chat_test_background_ended(void);                   /* those just ended, shown with how */
void ui_chat_test_bg_stop_click(int64_t thread, const char *id);   /* as a background task's stop clicked once */
bool ui_chat_test_bg_stop_asking(void);                    /* its stop's question is on screen */
void ui_chat_reveal(ui_thread *t, int seq);                 /* the conversation goes to that item (a sub-agent's card), open */
void ui_chat_open_agent(ui_thread *t, int seq);             /* a sub-agent: its conversation beside this one (else its card, open) */
int ui_chat_test_sub_items(void);                           /* items built in the sub-agent conversation beside, last frame */
void ui_notify_terminal(int64_t root, int slot, const char *title, const char *body);   /* view.c: a terminal program's notification */
bool ui_notify_away_test(void);   /* view.c: a self test's sink set: nobody counts as looking */
void ui_notify_test(void (*sink)(const char *id, const char *title, const char *body, bool ask));   /* self test: posts to sink */
void ui_notify_leave(void);   /* another environment is switched to (env.c): what the system still shows of this one's goes */
int ui_notify_test_shown(void);   /* self test: how many of those are kept count of */
void ui_notify_test_answer(const char *id, int action);    /* self test: as if answered on the notification (YC_NOTIFY_*) */
int ui_chat_test_queued(void);                              /* queued messages drawn after the conversation, last frame */
void ui_git_test_write_message(int64_t root);              /* self test: as "Write it with AI" */
void ui_thread_list_test_mark(int64_t thread, int what, int64_t value);   /* self test: pin, archive, snooze as the menu would */
void ui_thread_list_test_undo(void);
void ui_thread_list_test_search(const char *q);
int ui_thread_list_test_found(void);
void ui_thread_list_test_more(int64_t project, const char *q);   /* self test: that project's "N more…" as clicked (-1: its popover closed), q its search (NULL none) */
int ui_thread_list_test_more_listed(void);   /* the rows its popover lists, -1 not open */
int ui_thread_list_test_more_built(void);    /* the rows it built last frame (only those in view) */
bool ui_thread_list_test_listed(const ui_thread *t);
int ui_chat_test_sent_cards(void);
const char *ui_status_test_limits(void);
bool ui_status_test_limits_high(void);                    /* the status bar's usage limits as last built */
const char *ui_status_test_limits_detail(void);           /* their tooltip: every window, a line each */
bool ui_composer_test_command(ui_thread *t, const char *text);   /* self test: one of ycode's own commands typed and sent */
void ui_composer_test_follow_up(ui_thread *t, bool steer);  /* self test: the draft sent while the agent works */
void ui_chat_test_agents(int *rows, int *in_view, int *open); /* last frame: the list's sub-agent rows, the card gone to on screen, cards open */
int ui_chat_test_agents_waiting(void);   /* ... its rows that say their turn has not come (errands) */
const char *ui_chat_test_phrase(const ui_item *it);       /* a tool row's words as it shows them */
void ui_composer_attached(int64_t thread, int64_t project, int seq, const char *path, const char *error);   /* EV_ATTACHED */
const char *ui_composer_test_model_label(void);
void ui_composer_test_open_models(const char *query);   /* the model menu opened with query typed; NULL closes it */
int ui_composer_test_slash(void);                           /* rows of the "/" list last frame */
void ui_composer_test_paste_png(ui_thread *t, unsigned char *png, size_t n);
void ui_composer_test_paste_raw(ui_thread *t, unsigned char *raw, size_t n, int format);   /* U19: CUI_CLIP_* bytes */
cui_rect ui_composer_test_who_rect(void);           /* composer.c, self test: the @ list's second role or agent row */
int ui_composer_test_mention_who(void);              /* composer.c, self test: roles and agents in the @ list */
int ui_composer_test_mention_picked(bool *seen);     /* the row picked in it, and whether it was in view */
bool ui_composer_test_mention_accept(ui_thread *t);   /* composer.c, self test: Return taken by the @ list */
void ui_composer_test_send(ui_thread *t);                                        /* as the send button */   /* a picture as pasted (png handed over) */            /* composer.c: "model · level" as last built */
int ui_chat_test_driven_rows(void);   /* self test: the activity bar's rows of driven threads built last frame */
bool ui_chat_test_behind(void);       /* self test: the bar over the message box of what goes on behind the conversation is there */
int ui_chat_test_sub_list(void);   /* self test: rows of the panel's children list built last frame (J19) */
int ui_chat_test_sub_list_head(void);   /* self test: the children list's header built last frame (1) */
void ui_chat_test_sub_list_open(ui_thread *parent, bool open);   /* self test: as its header clicked */
void ui_chat_test_sub_remove(ui_thread *parent, ui_thread *c);   /* self test: as a row's remove clicked */
bool ui_chat_test_driven_tokens(void);   /* self test: a child's row showed its tokens */
void ui_own_go(int64_t thread, const char *what, int64_t id);   /* ownrow.c, plan 25 OT11: to that conversation, to its row that did it: "log" an activity entry's id, "thread" a conversation sent out */
void ui_own_frame(void);                                        /* each frame: the row found, gone to */
int ui_own_test_way(void);                                      /* self test: the row last gone to, 0 none */
void ui_own_test_hover(int64_t thread, int seq);
int ui_own_test_buttons(void);
const char *ui_own_test_meta(const ui_item *it, char *out, size_t cap);   /* what a row has at its end */
int ui_ownbot_test_went(void);   /* YC_OWN_* of the row last followed, 0 none */
void ui_ownsrv_test_went(int *files, int *logs, int *terms, int *tabs);
void ui_own_test_counts(int *many, int *rows, int *listed);   /* self test (ownrow.c): since asked last: cards of several, rows drawn, list rows built */
const char *ui_own_test_last(void);   /* the last one drawn: "verb|object|right end" (a card: "title|state|task") */
void ui_own_test_look(int64_t thread, int nth);   /* plan 26: the nth row of the card of agents sent to find something out, clicked */
void ui_own_test_looks(int *rows, int *failed);   /* ... since asked last: such rows drawn, those that found nothing */
void ui_own_test_click(int64_t thread, int seq, bool chevron);   /* that row clicked: on its words, or on its chevron */
const char *ui_ownwork_test_last(int *rows);     /* views/ownwork.c: of the last card of several put on the list of work: the last row, "its title|where it stands"; how many are built */
int64_t ui_ownwork_test_went(void);              /* the item a click on one went to since the last look: 0 the list, -1 none */
bool ui_chat_test_sent_card_meta(void);   /* self test: a dispatch card showed its time or tokens (J19) */
int ui_chat_test_named_avatars(bool reset);   /* self test: "@" chips drawn with a role's avatar */
bool ui_composer_test_direct_hint(void);
bool ui_composer_test_wt_no(void);
bool ui_chrome_test_status_wt(void);   /* self test: the status bar's branch shown as a worktree's (step 3) */   /* self test: the draft's folder cannot make a worktree (RK_WTCAN), so said */   /* self test: "ycode gives this to X directly" shown last frame (J12) */
void ui_composer_test_pick(ui_thread *t, const char *category, int k);   /* a config choice made as the composer would */                       /* the empty thread's line as last drawn */
void ui_composer_test_pick_other(ui_thread *t, const char *agent, const char *model);   /* another agent's model, as its menu item */
void ui_chat_test_toggle_group(int64_t thread);         /* the thread's last run opens or closes as a click would */
void ui_woke_test_toggle(int64_t thread);               /* views/wokerow.c: ... its last row of the turns the list of work woke it for, when nothing came after it */
const char *ui_woke_test_last(int *rows);               /* ... the last such row drawn, "its words|at the right|open or shut"; how many since the last look */
/* views/dock.c (batch 14): the project Dock, the rail or the bottom one, as the layout's setting says */
enum { UI_DOCK_NONE = 0, UI_DOCK_RAIL, UI_DOCK_BOTTOM };
bool ui_dock_rail_fits(cui_ctx *ui);                 /* dock.c: the rail and the sidebar beside it fit (auto picks the rail) */
bool ui_sidebar_floats(cui_ctx *ui, float rail);     /* dock.c: the sidebar floats over the main column (rail: its width taken first) */
int ui_dock_mode(cui_ctx *ui);                       /* which this frame */
void ui_dock_rail(cui_ctx *ui);                      /* the rail's column (nothing when it does not show) */
float ui_dock_rail_width(cui_ctx *ui);               /* its width now (opening, closing: on the way) */
void ui_project_initials(const ui_project *p, char out[8]);   /* two letters of its name, for a small badge */
void ui_home_path(const char *path, char *out, size_t cap);   /* the home folder as "~" */
void ui_dock_open(int64_t project);                  /* a tile clicked: its thread waiting longest, else as its row */
int ui_dock_test_rail(cui_ctx *ui);                  /* self test: tiles prepared last frame, 0 when it was not built */
bool ui_dock_test_card(void);                        /* self test: its hover card open, as the rail saw it */
bool ui_dock_test_bottom_card(void);                 /* self test: the bottom Dock's hover card open, as it saw it */
void ui_dock_bottom(cui_ctx *ui, cui_rect bar);      /* the handle in the status bar's middle, whether the Dock is up */
void ui_dock_layer(cui_ctx *ui);                     /* the bottom Dock: a layer over the window (ui_window's last part) */
int ui_dock_test_menu_kept(void);                    /* self test: frames the bottom Dock stayed open with a tile's menu open */
int ui_dock_test_drags(void);                        /* self test: bottom Dock drops that moved a project, since the last call */
bool ui_dock_test_notch(cui_rect *r);                /* self test: the handle on the message box (PREF_DOCK_AT), where */
int ui_dock_test_slots(float *x, int cap);           /* self test: the bottom Dock's tiles' middles, last frame */
void ui_dock_composer_at(cui_ctx *ui, cui_rect r, bool selected);   /* composer.c: a message box laid out (the handle may sit on it) */
bool ui_dock_may_be_bottom(void);                    /* the layout's Dock setting allows the bottom one (the handle's setting shows) */
bool ui_dock_test_bottom(int *tiles, float *width, bool *handle);   /* self test: open last frame; its tiles, width; the handle shown */
bool ui_dock_test_hint(void);                        /* self test: "group by folder?" shown */
void dockhint(cui_ctx *ui);                          /* dockhint.c: "group by folder?", a layer over the Dock's */
void ui_dock_lift(cui_ctx *ui);                      /* dockdrag.c: the dragged tile, the last layer */
int ui_dock_test_panel(cui_ctx *ui, cui_rect *r, float *wide);   /* self test: the Dock's panel: cells built last frame (0: it does not show), where, how wide the rail's is */
int ui_dock_test_live(int64_t project, cui_rect *r, int *rest, int *state);   /* ... the live row's chips (docklive.c): how many, those behind the last; a project's, where (w 0 not in the line; project -1 the last one), its TILE_* */
bool ui_dock_test_live_list(void);                   /* ... the list behind the last chip open */
int ui_dock_test_handle(int count[5], int *group);   /* self test: the handle's kinds (the panel's), how many of each TILE_*; the project groups' dot (the strip's), -1 none */
int ui_dock_test_dones(void);                        /* self test: the handle's green rings since the last call */
bool ui_dock_test_naming(void);                      /* ... a space's name being typed in it */
void ui_dock_test_filter(const char *text);          /* ... its filter as typed */
cui_rect ui_dock_test_tile(int kind, int64_t id);    /* self test: a tile's place (dockdrop.h DT_*), w 0: not laid out */
bool ui_dock_test_dragging(void);
/* views/introview.c (plan 26 step 2) */
void ui_intro_open(int64_t project);
bool ui_intro_dialog_open(void);
void ui_intro_dialog(cui_ctx *ui);
int ui_intro_test(int k, const char **text, bool *mine, const char **fresh, bool *stale, const char **error);   /* self test: 0 not here, 1 at work, 2 idle */
void ui_intro_test_type(int k, const char *text);    /* a line edited and saved */
void ui_intro_test_do(int what, int k);              /* YC_INTRO_* */
void ui_intro_test_close(void);
/* views/turnsview.c (plan 26 step 3b): what turns changed in the folders their conversation works in besides its own */
typedef struct {            /* a row of RK_TURNFOLDERS; path points into the copy's data: until its next version */
    int64_t row;
    int turn;               /* 0: the last going back's */
    int64_t project, worktree;
    int files, added, removed;
    bool missed;            /* no snapshot in time: not known */
    const char *path;
} ui_turn_folder;
void ui_turns_init(void);
const ui_turn_folder *model_turn_folders(int64_t thread, int prio, int *n, bool *known);
int64_t ui_turn_root(const ui_turn_folder *f);            /* 0: its folder is not on the list any more */
int ui_turn_elsewhere(const ui_thread *t, int turn, int *files);   /* other folders the turn changed something in, their files */
bool ui_turn_shown(const ui_thread *t);                   /* the changes shown are a turn's of it, in whichever folder */
int64_t ui_turn_shown_root(const ui_thread *t);           /* the other folder's they are in, 0 none (or its own) */
void ui_turn_shown_name(const ui_thread *t, char *out, size_t cap);   /* "" its own */
bool ui_turn_gone(const ui_thread *t);                    /* the turn shown is not one of its any more */
void ui_turn_pick(ui_thread *t);                          /* a turn just asked for: shown where it changed something */
void ui_turn_where(cui_ctx *ui, ui_thread *t);            /* over its files: which folder they are in */
void ui_turns_back_asked(ui_thread *t, int turn);         /* the dialog opens */
void ui_turns_back_list(cui_ctx *ui, ui_thread *t, int turn);
bool ui_turn_note(cui_ctx *ui, ui_thread *t, ui_item *it, const char *text);   /* false: another note */
void ui_turn_undo(const ui_thread *t);
int ui_turn_test_where(int *missed);
void ui_turn_test_back(int *back, int *left, int *busy);
bool ui_turn_test_undo(int64_t thread);

/* groups.c, views/groupview.c (plan 26 step 3): project groups */
void ui_group_take(const yc_msg *m);                 /* EV_GROUP */
void ui_group_done(const yc_msg *m);                 /* EV_GROUP_DONE */
void ui_group_free(ui_project *p);
bool ui_group_has(const ui_project *g, int64_t project);
bool ui_group_root(const ui_project *g, int64_t root);   /* the folder of one of its members */
ui_project *ui_group_in_front(void);                 /* the window is on a group's own folder: it; NULL not */
ui_project *ui_group_view_member(const ui_project *g);   /* the member its views are on, NULL its own folder */
int ui_group_send(int what, int64_t id, const char *name, const int64_t *members, int n, int64_t space);   /* YC_GROUP_*; its answer's number */
bool ui_group_answer(int asked, int *result, int64_t *id, const char **why);
void ui_group_new_open(int64_t project);             /* the dialog, that project ticked (0 none) */
void ui_group_edit_open(int64_t group);
bool ui_group_dialog_open(void);
void ui_group_dialog(cui_ctx *ui);
int ui_group_project_menu(cui_ctx *ui, const ui_project *p);   /* a project's menu: its list of work, "Introduction...", "New project group..."; a group's: its list, "Members..." (UI_PICKED_*) */
const char *ui_remove_text(const ui_project *p);     /* what removing it is called in a menu */
void ui_group_where(cui_ctx *ui);                    /* over the search: which member it is on */
void ui_group_show_changes(cui_ctx *ui, ui_project *g, const ui_project *member);   /* the Git view, on that member */
/* views/leadpanel.c and those it names (plan 30): a project's list of work, beside its main conversation and those that do its items, or a page of its own */
int64_t ui_lead_page_of(const ui_thread *t);         /* the project whose list t (its main conversation, one that does an item of it, a draft) is shown with, 0 none */
void ui_lead_page(cui_ctx *ui, ui_thread *t);
int64_t ui_lead_page_drawing(void);                  /* the project whose list's page is drawn now (chat.c), 0 none */
int64_t ui_lead_page_item(void);                     /* ... the item its conversation does, 0 the main one */
float ui_lead_page_room(void);                       /* ... the width that gives it */
void ui_lead_header(cui_ctx *ui);                    /* ... in its header: the panel's toggle, what waits for the person while that is away */
bool ui_lead_title(cui_ctx *ui, const ui_thread *t); /* views/workhead.c: ... its title there: the project's name, or that (the way back) and the item; false: as any other's */
void ui_lead_line(cui_ctx *ui, const ui_thread *t);  /* ... under the header: how the item is, and what there is to know of it unfolded (nothing in the main one) */
const char *ui_lead_says_to(const ui_thread *t);     /* ... in its message box while that is empty: whom it is said to; NULL as in any other. The frame's */
void ui_lead_asks(cui_ctx *ui, const ui_thread *t);  /* ... over the message box: what the item asks of the person */
bool ui_lead_panel_open(void);
void ui_lead_panel_toggle(void);
void ui_lead_forget(void);                           /* another environment is current: what is open of the lists, half typed in them, gone */
void ui_lead_open(int64_t project);                  /* the page come to, at the list; at one item of it: its conversation, where it has one */
bool ui_lead_go_waiting(int64_t project);            /* to what waits for the person on it; false: nothing does */
void ui_lead_open_item(int64_t project, int64_t item);
void ui_lead_make_keeper(int64_t project);           /* a draft that will be the main conversation from its first message on */
void ui_lead_hand(int64_t thread, int64_t project);  /* a conversation handed over to the one that keeps project's (asked about first, when it has to be) */
bool ui_lead_menu_item(cui_ctx *ui);                /* a menu's "Open the list" */
cui_rect ui_lead_test_menu_item(void);              /* self test: where that is in the menu that is open; h 0 no menu with it was, since this was asked last */
void ui_lead_thread_menu(cui_ctx *ui, const ui_thread *t);   /* of a conversation's menu, with a line over them: its list opened; made the main one; handed over to one. Nothing where it can be neither */
bool ui_lead_hand_answer(const yc_msg *m);           /* leads.c: what the core said to that; false: not its */
void ui_lead_dialogs(cui_ctx *ui);
int ui_lead_test_view(int64_t *item);                /* self tests: the panel's view, the item it is at */
void ui_lead_test_show(int view, int64_t item);
char ui_lead_test_drew(void);                        /* 'b' beside, 'o' over the conversation, 'n' away */
int64_t ui_lead_test_card(float *shown, float *whole);   /* the item whose card is over the message box, 0 none; its height, and what is in it */
bool ui_lead_test_unfolded(void);                    /* what there is to know of the item is there, under its line; as a click on that */
void ui_lead_test_unfold(bool open);
int ui_lead_test_built(double *ms);                  /* the rows built last frame, how long the list took */
cui_rect ui_lead_test_row(int64_t item);             /* where its row was, h 0 not built */
bool ui_lead_test_in_view(int64_t item);             /* ... and seen, all of it */
void ui_lead_test_list(const char *find, int later_open, int over_open, float y);   /* -1: as it is */
int ui_lead_test_log(int decided);
int ui_lead_test_asks(void);                         /* the handing over's dialog: YC_LEADNO_* it is about, 0 not open */
void ui_lead_test_hand(int sure);                    /* ... answered (YC_HAND_*), 0 closed */
bool ui_lead_test_swap(int64_t item, const char *agent);
void ui_lead_test_ask(int what, int64_t item);
cui_rect ui_lead_test_number(int *note);              /* the settings' field of how many at once, h 0 not built; what is said under it: 0 nothing, 1 no number, 2 the most there may be, 3 all projects' raised, 4 all projects' are fewer */
void ui_lead_test_type(const char *text);            /* at the panel's foot, and Enter */
void ui_lead_test_lost(const char *text);            /* ... as if it had been, and no answer will come */
const char *ui_lead_test_typed(void);                /* ... what is in it */
void ui_lead_test_press(int64_t item, const char *id);   /* a button of that item's card, by its id, once it can be pressed (item 0: the card that the list stopped) */
bool ui_lead_test_pressed(void);
cui_rect ui_lead_test_member(int at);                /* a project group's at the foot: where that member's line is in the open menu; -1: the menu's button */
void ui_lead_test_item_end(void);                    /* an item's page scrolled to its end */
/* views/grouplist.c (plan 27 step 4) */
int ui_groups_count(void);
float ui_groups_height(int most_rows);                   /* the section's list: its rows, at most most_rows */
void ui_groups_sum(int *waiting, int *running, int *review);
void ui_groups_list(cui_ctx *ui);
void ui_group_roots(cui_ctx *ui, void (*body)(cui_ctx *ui), float least);   /* a view of folders: in a project group, under its open member's row, `least` high at least; else as it is */
void ui_group_roots_unfold(void);                        /* the open member's view is to be seen */
int ui_group_roots_level(void);                          /* where the view's outermost rows are, while it is drawn: 1 under its member's row, else 0 (kit_level_x) */
float ui_group_roots_least(float spare);                 /* what the rows take where `spare` is left over the least of the rest */
float ui_group_roots_taken(void);                        /* what they took last frame, 0 no group */
float ui_group_idle_height(const ui_project *g, float room);
void ui_group_idle(cui_ctx *ui, ui_project *g, int64_t thread, float h);   /* a group's blank page: its members */
int ui_groups_test_rows(void);                           /* self test: rows drawn since asked */
void ui_groups_test_open(int64_t group);
int ui_group_test_roots(cui_rect *first, bool *folded);
cui_rect ui_group_test_root(int i);
int ui_group_test_idle(cui_rect *first);
void ui_group_strip(cui_ctx *ui, const ui_thread *t, float width);   /* over the message box: the members with uncommitted changes */
int ui_group_test_strip(int *more);
void ui_group_test_name(const char *s);
void ui_group_test_filter(const char *s);
void ui_group_test_tick(int64_t id, bool on);
void ui_group_test_ok(void);
void ui_group_test_close(void);
void ui_test_remove_ok(void);                        /* actions.c: "Remove project?" answered yes */
int ui_group_test_dialog(const char **why);          /* ticked, -1 not open */
void ui_group_test_show(cui_ctx *ui, int64_t group, int64_t member);
/* views/groupcommit.c (plan 26 step 3d): several members' changes committed at once */
void ui_group_commit_open(int64_t group, int64_t thread);   /* thread: whose changes are ticked, 0 none's */
void ui_group_commit_dialog(cui_ctx *ui);
bool ui_group_commit_done(const yc_msg *m);          /* EV_GIT_DONE: one of its */
int ui_group_commit_test(int64_t project, int *on, int *all, const char **said);
const char *ui_group_commit_test_message(int64_t project);
bool ui_group_commit_test_open(void);
void ui_group_commit_test_tick(int64_t project, const char *path, bool on);
void ui_group_commit_test_say(int64_t project, const char *msg);
void ui_group_commit_test_write(int64_t project);
void ui_group_commit_test_go(void);
void ui_group_commit_test_close(void);
/* views/spacedlg.c (batch 23): the spaces' menus' items and dialogs */
const char *ui_name_problem(const char *typed, char out[YCS_NAME_CAP]);   /* a space's or a group's name, trimmed into out; what is wrong with it, NULL nothing */
bool ui_holds(const char *s, const char *q);         /* q somewhere in s, ASCII case aside */
enum { UI_PICKED_NONE = 0, UI_PICKED_ITEM, UI_PICKED_DIALOG, UI_PICKED_NAME };   /* a menu's pick: one opened a dialog; the name to be typed in place */
int ui_space_choice_menu(cui_ctx *ui, int64_t shown, bool all, int64_t *space);   /* which space (all: "every space" too), then the shown one's own items */
int ui_space_manage_menu(cui_ctx *ui, int64_t space, bool inline_name);   /* renamed, its projects, disbanded */
int ui_space_project_menu(cui_ctx *ui, const ui_project *p);   /* a project's: into a space, a new one, out */
void ui_space_new_open(int64_t project);             /* the dialog (project: ticked already, 0 none) */
void ui_space_choose_open(int64_t space);
void ui_space_rename_open(int64_t space);
int64_t ui_space_beside(const char *path);           /* the space most projects beside that folder are in, 0 none */
void ui_space_field(cui_ctx *ui, const char *id, int64_t *space);   /* a form's choice of one, or none */
bool ui_space_tidy_can(void);                        /* two projects in no space have a folder in common */
void ui_space_tidy_open(void);
bool ui_space_dialog_open(void);
void ui_space_dialogs(cui_ctx *ui);
int ui_space_test_dialog(int *n);                    /* self test: which is open, what is ticked in it */
void ui_space_test_name(const char *name);
void ui_space_test_tidy_ok(void);
void ui_test_trust_ok(void);                         /* self test: actions.c, "Trust and add" */
cui_rect ui_dock_test_rect(void);                    /* self test: the open Dock's rectangle */
double ui_dock_test_build_ms(void);                  /* self test: the open Dock's longest build since the last call */
int ui_dock_test_pings(void);                        /* self test: the handle's pings since the last call */
void ui_dock_key_open(cui_ctx *ui);                  /* UI_K_DOCK */
void ui_dock_next_waiting(void);                     /* UI_K_NEXT_WAITING */
void ui_dock_project(int place);                     /* UI_K_PROJECT_1..9 */
void ui_frame_row(cui_ctx *ui, cui_box *b);          /* chrome.c: the row of the rail and the sidebar's split */
/* the window's parts the layouts' trees put together (ui/layout/presets.c, tree.h): chrome.c's frame */
void ui_frame_sidebar_split(cui_ctx *ui, kit_split_opts *o);   /* the sidebar's card beside the main column */
void ui_frame_sidebar_top(cui_ctx *ui);                       /* the sidebar's bar, or room under the title bar */
void ui_frame_term_split(cui_ctx *ui, kit_split_opts *o);      /* the content's card over the terminal's */
void ui_frame_term(cui_ctx *ui);                              /* the terminal panel in its card */
void ui_frame_main_top(cui_ctx *ui);                          /* the main card's bar (A), the sidebar's toggle (C) */
/* sidebar.c: A's sidebar */
void ui_aside_context(cui_ctx *ui);                           /* the project button, the view's tools */
void ui_aside_view(cui_ctx *ui);                              /* the files, search or Git view */
void ui_aside_bots(cui_ctx *ui, kit_stack_section *s);               /* the Bots section, folding */
void ui_aside_bots_list(cui_ctx *ui);
float ui_aside_view_height(cui_ctx *ui);                              /* what the view has this frame, 0 not in the sidebar */
void ui_aside_groups(cui_ctx *ui, kit_stack_section *s);             /* the project groups section (none: not there) */
float ui_aside_view_least(void);                                      /* the view's least height, a project group's rows aside */
void ui_aside_threads(cui_ctx *ui, kit_stack_section *s);            /* the threads section, its height dragged */
void ui_bench_threads(cui_ctx *ui, kit_stack_section *s);            /* the workbench's: not folding, its foot (the files' top) dragged */
/* threadpage.c: C's sidebar, page and panel */
void ui_csection_bots(cui_ctx *ui, kit_stack_section *s);
void ui_cbots_list(cui_ctx *ui);
void ui_csection_groups(cui_ctx *ui, kit_stack_section *s);
void ui_csection_threads(cui_ctx *ui, kit_stack_section *s);
void ui_cpage_card(cui_ctx *ui, cui_box *b);                  /* the card; what the page needs this frame */
void ui_cpage_split(cui_ctx *ui, kit_split_opts *o);           /* the page beside the panel */
void ui_cpage_page(cui_ctx *ui);                              /* the conversation */
void ui_cpanel_head(cui_ctx *ui);                             /* the panel's bar */
void ui_cpanel_body(cui_ctx *ui, cui_box *b);
void ui_cpanel_drawer(cui_ctx *ui, kit_split_opts *o);         /* the drawer beside the panel's content */
void ui_cpanel_views(cui_ctx *ui);
void ui_cpanel_content(cui_ctx *ui);                          /* a tab, the terminals or the launcher */
void ui_cpage_picker(cui_ctx *ui);                            /* quick open over the card */
void ui_panel_toggle(void);
bool ui_panel_has_tab(void);                            /* threadpage.c: the panel has a file's or a diff's tab to show */
bool ui_panel_blank(void);                             /* "+" was pressed there: it shows what can be opened, no tab is the active one */
void ui_panel_show_view(int view);                     /* the panel open on a sidebar view (VIEW_*) */
void ui_panel_show_changes(ui_thread *t, int turn);    /* the panel open on the thread's diff tab (turn 0: every change) */
cui_rect ui_threadpage_test_plus(void);   /* self test: the "+" of the panel's tabs */
const char *ui_threadpage_test_drew(bool *launcher_shown);
int ui_threadpage_test_squeezed(void);   /* self test: frames with the panel half way to or from maximized since the last call */
float ui_threadpage_test_squeeze_span(void);   /* self test: how far the panel's left end moved on those frames */
bool ui_threadpage_test_drawer_open(void);             /* self test: the drawer fully open last frame */   /* self test: "p" page, "P" panel, "M" panel over the page */
void ui_main_panes(cui_ctx *ui);                        /* view.c: the panes and their tabs' content */
void ui_threadlist_test_indent(float *head, float *child);   /* self test (T8): the heading's and a row's first icon, x, as painted */
void ui_thread_list(cui_ctx *ui);                       /* threadlist.c: the list, filling its box */
void ui_thread_list_locate(int64_t project);            /* batch 23: the project scrolled to, its space chosen, its section and group open */
cui_rect ui_thread_list_test_row(int64_t thread, int group);   /* self test: where its row (threadlist_internal.h's groups) was last frame; w 0 not built */
bool ui_thread_list_test_lit(int64_t thread);           /* ... drawn as the one that is shown (a project's heading: its number below 0) */
cui_rect ui_thread_list_test_section(int64_t space);
int ui_sidebar_test_projects(int *built);               /* sidebar.c: the project button's list with spaces: its rows, those built */
void ui_sidebar_test_project_query(const char *q);
cui_rect ui_thread_list_test_switch(void);
bool ui_thread_list_test_choices(void);                 /* its menu open */
cui_rect ui_thread_list_test_view(float *scrolled);                /* where its rows show */
int ui_activity_test(cui_rect *part, cui_rect *head, int *rows_built, int *made_n);
bool ui_activity_test_has(int64_t thread, char *kind);
cui_rect ui_conversation_test_project(void);            /* chat.c: the project's name under the page's title */
void ui_themes_frame(cui_ctx *ui);                       /* look/userthemes.c (S6): the user's themes, each frame */
int ui_themes_bad(int i, const char **name, const char **why);   /* the files not loaded: their count; i < count fills name, why */
int ui_themes_more(void);                                /* the files left out past the limit */
/* views/roles.c (batch 8): RK_ROLES decoded, the settings' Roles page, the role's dialog */
typedef struct { char id[33], name[65], agent[129], icon[33]; int color; bool bot; } ui_role;   /* a role, or a bot ("bot:<n>": batch 21); agent "": a role with none of its own */   /* icon: an agent id whose mark it shows, "" its name's first character; color 1..KIT_BADGE_COLORS, 0 by its id */
void ui_role_avatar(cui_ctx *ui, const ui_role *r, float cx, float cy, float d);   /* roles.c: its mark or first character on its color, d across */
void ui_role_kit_avatar(const ui_role *r, kit_avatar *out);   /* roles.c: its avatar for kit's chips, menu items and rows */
int ui_roles(const ui_role **out);             /* the roles */
int ui_who(const ui_role **out);               /* the roles, then the bots (when they are on): everyone but the agents an "@" may name */
char *ui_named_in(const char *text);           /* composer.c, J10: the roles and agents "@Name" in it, ids a line each; NULL none */
const ui_role *ui_role_find(const char *id);   /* "role:<id>" or its id; NULL none (or deleted) */
/* msgcard.c (J60): a message from another thread drawn as cards in place of the bubble; false: it has none (an item of the
 * person's), drawn as before. ui_msgcard_is: its input is cards, not attached files */
bool ui_msgcard_item(cui_ctx *ui, ui_thread *t, const ui_item *it);
bool ui_msgcard_is(const ui_item *it);
struct yc_card_view;
/* one waiting in the queue: a line a card (who, how it ended, when it goes); what was clicked: YC_QUEUE_REMOVE, YC_QUEUE_SEND_NOW, -1 none */
int ui_msgcard_queued(cui_ctx *ui, ui_thread *t, const struct yc_card_view *c, int n);
const char *ui_msgcard_test_queued(void);   /* self test: the last such line's words */
float ui_msgcard_estimate(const ui_item *it, float width);   /* its cards' height before measured; 0 none */
int ui_msgcard_test_drawn(bool legacy);
const char *ui_msgcard_test_task(bool toggle);   /* self test: the last row drawn of a background task that is over: "title|end|open or shut|tail=lines|out=bytes|end=at its end"; toggle: it opens or closes as a click would */
void ui_roles_page(cui_ctx *ui);
void ui_skills_page(cui_ctx *ui);                /* views/skillsview.c (batch 8 step 4) */
void ui_skill_staged(const yc_msg *m);           /* EV_SKILL_STAGED: its confirmation */
void ui_skill_dialogs(cui_ctx *ui);              /* "add a skill", its confirmation */
void ui_home_short(const char *path, char *out, size_t cap);   /* views/storageview.c: "~/..." for the home folder, the middle cut past 70 */
int64_t ui_midnight(int64_t at);   /* ... the first second of the day it is of, here: what lists go by, with "today" and "yesterday" */
void ui_ago(int64_t then, int64_t now, char *out, size_t cap);   /* views/threadlist.c: "now", "5m", "2h", "3d", "1w" */
void ui_mcp_page(cui_ctx *ui);                   /* views/mcpview.c (batch 8 step 5) */
void ui_mcp_dialog(cui_ctx *ui);                 /* "add a server" / editing one */
int ui_mcp_test(int *claude);                    /* self test: library servers, Claude's own */
int ui_mcp_test_codex(void);   /* self test: Codex's own servers listed (J43) */
int ui_mcp_test_login(void);   /* self test: a login's state shown (J45) */
bool ui_mcp_test_http(const char *name);
void ui_mcp_test_login_start(const char *agent, const char *name);
bool ui_mcp_test_own_off(const char *cli, const char *name);
void ui_mcp_test_own_set(const char *cli, const char *name, bool on);
const char *ui_mcp_test_seen(const char *name);  /* J42: its last status seen, NULL none */
kit_pair_list *ui_mcp_test_form(const char *name, const char *url, bool *wrong);   /* self test: the open form made an http one with these (NULL: as it is); its headers */
void ui_mcp_test_add(const char *name, const char *command, const char *env);
void ui_mcp_test_add_args(const char *name, const char *command, const char *args);   /* self test: a stdio server with arguments */
bool ui_skill_test_staged(char *name, size_t cap);   /* self test: one waits for its confirmation */
const char *ui_skill_test_update_diff(void);   /* self test: the update offered (its diff), NULL none */
void ui_skill_test_add(const char *source, bool project);
void ui_skill_test_add_for(const char *source, bool project, const char *role);   /* J33: role NULL everyone */
void ui_skill_test_enable(const char *name, bool on);   /* J32 */
bool ui_skill_test_off(const char *name);
void ui_skill_test_confirm(bool install);
int ui_skill_test_links_asked(void);       /* self test: links elsewhere the confirmation asks about */
bool ui_skill_test_row(const char *name, char *reported, size_t cap, bool *folder);   /* self test: a row, who reported it, whether it has a folder */
void ui_skill_test_replace_links(bool on);  /* self test: its checkbox */
int ui_skills_test(void);
void ui_role_dialog(cui_ctx *ui);
void ui_role_test_save(const char *name, const char *agent, const char *background);
void ui_role_test_more(void);                    /* self test: its "Advanced" open */
bool ui_role_test_starter(int i, bool save);     /* self test: a starter picked (its card filled in), then saved */
void ui_role_test_open(const char *id);
void ui_role_test_bottom(void);
void ui_role_test_resave(const char *id, const char *name);
bool ui_picker_test_offers(int name);   /* picker.c, self test: the command (TR_*) is in the palette and the menus */
void ui_role_test_close(void);
int ui_role_test_avatars(bool reset);
int ui_role_test_choices(void);   /* self test: the open role dialog's model choices (its agent's reported ones; 0 typed) */   /* self test: role avatars drawn since the last reset */
const char *ui_role_test_start_label(void);   /* self test: mock Claude's "agent itself" row's model field */
void ui_storage_page(cui_ctx *ui);                       /* storageview.c: the settings' Storage page (worktree step 6) */
void ui_usage_page(cui_ctx *ui);                         /* usageview.c: the settings' Usage page (F11): each agent's usage limits */
void ui_usage_test(int *agents, int *windows);           /* self test: agents and windows shown last frame */
void ui_usage_kinds(void);                               /* usageview.c: RK_USAGE's and RK_USAGE_HEAT's decoding (model_res_kinds) */
int ui_usage_test_asks(void);
void ui_usage_page_part(int part);                       /* the Usage page's part: 0 statistics, 1 quota */
void ui_usage_test_stats(int *tiles, int *bars, int *rank, int *days);   /* self test: what the statistics drew last frame */
void ui_usage_test_set(int range, int back, int group);  /* self test: the range (0 day .. 4 all), how many of them ago, and the grouping (-1 as it is) */
void ui_usage_test_period(int preset, bool open);        /* self test: a preset of the period's popover (3: the last 30 days; -1 none), the popover opened */
void ui_usage_test_quota(int *agents, int *windows, int *balances, int *auth, int *transient);   /* self test: the quota part last frame (sections, windows, balances, errors) */
void ui_usage_test_cli(int *answered, int *errors);   /* self test: CLI accounts with their own windows shown; CLI errors shown */
void ui_quota_money(double amount, const char *currency, char *out, size_t cap);   /* "¥86.20", "$12.50", "3.20 EUR" */
void ui_quota_window_name(const char *name, char *out, size_t cap);   /* "5h" → "5-hour window", "week Gemini" → "Weekly · Gemini" */
const char *ui_quota_summary(const char *agent);
void ui_quota_summary_of(const char *json, size_t n, char *out, size_t cap);   /* the same from a quota JSON (the dialog's test) */   /* a profile's quota in a few words (RK_QUOTA), "" none: the provider cards */
int ui_storage_test(int *loose);
int64_t ui_storage_test_id(const char *path);
int64_t ui_storage_test_id_state(const char *path, int *state);                         /* self test: the worktree rows built, the loose folders listed */
size_t ui_files_test_bytes(void);   /* self test: the bytes of a file that is not text, shown in hex last frame */
void ui_files_test_csv(int *rows, int *cols);           /* files.c (F14), self test: the table's rows and columns as last built */
void ui_export_thread(ui_thread *t);                    /* actions.c (F9): its conversation as Markdown, to a file chosen */
void ui_new_bot(void);                                  /* bots.c: the dialog that makes one */
void ui_bot_dialog(cui_ctx *ui);
void ui_new_bot_again(void);                            /* it comes again, what was written in it kept */
/* botmove.c */
void ui_bot_move_ask(int64_t bot);                      /* the dialog that moves it to another computer */
void ui_bot_move_dialogs(cui_ctx *ui);
void ui_bot_move_answer(yc_msg *m);                     /* model.c: EV_BOT_PACK (its blob may be taken) */
bool ui_bot_lives_row(cui_ctx *ui);                     /* the new bot's dialog: which computer; true: the window goes to another, the dialog comes again there */
void ui_bot_lives_go(const char *env);
void ui_bot_move_test(int64_t bot, const char *to);     /* self tests */
void ui_bot_move_test_state(int *at, int64_t *made, int *autos, int *left, bool *paused);
void ui_bot_move_test_close(bool open_it);
const ui_bot *model_bot(int64_t id);
bool ui_bots_on(void);                           /* bots.c (12-10): the setting bots.enabled (off: only roles) */
bool ui_bot_shown(const ui_bot *b);              /* ...on, and there */
void ui_bot_ask(int64_t bot, const char *text);  /* bots.c: a new conversation with it at its own place, text in its composer */
bool ui_bot_auto(const ui_bot *b);               /* bots.c, J51: its auto mode is on */
void ui_bot_arrived(const ui_bot *b);                   /* model.c's EV_BOT: one made from here, its draft opened */
void ui_bot_test_go(void);   /* self test: the dialog's Create */
void ui_bot_test_fill(const char *name, const char *agent, const char *soul);   /* self test: the dialog's fields */
void ui_bot_test_create(const char *name, const char *agent, const char *soul);   /* self test */
void ui_bot_test_close(void);
bool ui_bot_test_open(const char *name, const char *soul);
void ui_bot_when_words(const char *schedule, int64_t at, char *out, size_t cap);   /* "Every day 09:00", "Once, Wed 18:00"; a cron of its own as it is */
void ui_bot_when_text(int64_t t, char *out, size_t cap);   /* "Wed 18:00" near, else the date */
bool ui_bot_card(cui_ctx *ui, const ui_thread *t, const ui_item *it, const char *text);   /* botcards.c: a note with a card, drawn */
int ui_bot_card_there(const ui_bot *b, int64_t automation, int64_t ask);   /* one of the two (the other 0): 1 there, 0 not here yet, -1 gone */
void ui_bot_card_body(cui_ctx *ui, const ui_bot *b, int64_t automation, int64_t ask, const char *words, double since);   /* in the caller's box; words: while it is not here; since: seconds it has been in view */
void ui_bot_cards_test(int *autos, int *asks, int *open);
int64_t ui_bot_cards_test_open(int64_t bot, int kind, int n);
/* botskills.c (BR2): in its settings; a card's body for one that waits (w: RK_BOT_HOME's, RK_BOT_SKILLS'); the note of a turn that
 * learned one (false: not such a note); the dialogs (one whole, "delete it?") */
void ui_bot_skills_section(cui_ctx *ui, const ui_bot *b);
void ui_bot_skill_card(cui_ctx *ui, const ui_bot *b, struct yyjson_val *w);
bool ui_bot_skill_note(cui_ctx *ui, const ui_thread *t, const ui_item *it, const char *text);
void ui_bot_skill_dialogs(cui_ctx *ui);
bool ui_bot_skills_test(int64_t bot, int *live, int *waits, int *refused);
bool ui_bot_skills_test_send(int64_t bot, int op, const char *name);
void ui_bot_skills_test_show(int64_t bot, const char *name);
const char *ui_bot_skills_test_text(void);
void ui_bot_skills_test_drawn(int *notes, int *undos, int *cards);
void ui_bot_channels_section(cui_ctx *ui, int64_t bot);   /* botchannels.c: who can reach it */
void ui_bot_channels_test(int64_t bot, int *chans, int *pending, int *requests, int *members);
void ui_bot_channels_test_confirm(void);
void ui_bot_channels_test_let_in(void);
bool ui_bot_channels_test_new(const char *kind, const char *const *values, bool save);
void ui_bot_channels_test_sign(const char *kind, int op);
const char *ui_bot_channels_test_signing(int *modules);
int ui_bot_channels_test_state(void);             /* its first channel's: YC_CH_*, -1 not running */
/* botpage.c (docs/design/bot/page.md) */
float ui_main_width(cui_ctx *ui);                       /* threadpage.c: the main card's width (not what grew past it) */
bool ui_cpage_panel_front(void);                        /* threadpage.c: C's panel is where the person is (M.panel_front, or it covers the page) */
void ui_threadpage_test_press(bool panel);              /* self test: a press in the page or the panel, next frame */
bool ui_agent_start_pick(cui_ctx *ui, const char *agent, char *model, size_t mcap, char *effort, size_t ecap);   /* roleform.c: an agent's model and effort, one field (P5b: an automation's) */
const ui_bot *ui_bot_page_bot(const ui_thread *t);       /* the bot whose home t (or its draft) is in, NULL none */
const ui_bot *ui_bot_page_drawing(void);                 /* the bot whose page draws its conversation now (chat.c's header) */
float ui_bot_page_room(void);                            /* ... the width it gives it, 0 none draws */
/* its panel's views */
enum { BOT_VIEW_HOME, BOT_VIEW_AUTO, BOT_VIEW_MEMORY, BOT_VIEW_SETTINGS, BOT_VIEWS };
void ui_bot_page_show(int64_t bot, int view);            /* its page with its panel at that view */
void ui_bot_automations(int64_t bot);                    /* ... its overview */
void ui_bot_memory(int64_t bot);                         /* ... its memory */
void ui_bot_page_picked(void);                           /* a conversation picked in the panel: put away when it covers it */
void ui_bot_page_test_scroll(float y);                   /* self test: the view's scroll there */
void ui_bot_page_test_scrolled(cui_ctx *ui, const char *id);   /* ... in the view's scroll */
int ui_bot_page_test_view(int set);                      /* self test: the panel's view drawn last (set >= 0: that one next) */
void ui_bot_page_test_menu(bool open);                   /* self test: the header's conversations menu */
/* bothome.c: the overview */
void ui_bot_overview(cui_ctx *ui, const ui_bot *b);
struct yyjson_val *ui_bot_home(int64_t bot);             /* RK_BOT_HOME's, read once a version; for this frame only; NULL not here yet */
bool ui_bot_home_wait(cui_ctx *ui, int64_t bot, const char *id, int rows, float row_h);   /* its first look: placeholders, or why not (reswait.c) */
void ui_bot_overview_test(int *waits, int *works, int *rows, double *ms);
int ui_bot_look_test(int64_t bot, int *state, bool *looking, int64_t ids[5], const char *what[5], int64_t *thread);
void ui_bot_look_test_do(int64_t bot, int op, int64_t id);
bool ui_bot_test_automations(int64_t bot, int *n, int *runs, int *last_status);
int64_t ui_bot_test_auto_id(int64_t bot, int i);
enum { UI_AUTO_WEEKLY = 4, UI_AUTO_CUSTOM };   /* (bots.c PRESET_*) */
void ui_bot_test_auto_fill(const char *name, int preset, unsigned days, int minute, const char *cron);
bool ui_bot_test_auto_form(int *preset, unsigned *days, int *minute, const char **next, bool *bad);
bool ui_bot_test_auto_on(int64_t bot, int i);
int ui_bot_test_runs(int64_t bot, const char *name, int status);
int ui_bot_test_recent(int64_t bot, int kind);
/* bots.c, botcards.c: parts of it */
void ui_bot_automation_edit(int64_t bot, int64_t id);    /* its page at one automation's form (id 0 a new one) */
void ui_bot_automation_view(cui_ctx *ui, const ui_bot *b);
void ui_bot_auto_when(struct yyjson_val *a, bool next, char *out, size_t cap);   /* "Each minute, woken when it says something new · next Wed 18:00" */
void ui_bot_ask_body(cui_ctx *ui, struct yyjson_val *root, struct yyjson_val *q);   /* a question or a proposal, answered in it */
int ui_bot_run_tone(int status);
void ui_bot_page_open(int64_t bot);                      /* its main conversation (or its draft) shown, the panel open */
void ui_bot_page(cui_ctx *ui, ui_thread *t, const ui_bot *b);
void ui_bot_page_header(cui_ctx *ui, ui_thread *t, const ui_bot *b);
bool ui_bot_page_panel_open(void);
void ui_bot_page_toggle(void);
bool ui_bot_page_clear(ui_thread *t);                    /* "/clear" in a bot's main conversation: a new one; false not one */
void ui_bot_page_dialogs(cui_ctx *ui);                   /* "start a new main conversation?" */
/* botsettings.c: the page's "Settings" */
void ui_bot_settings(cui_ctx *ui, const ui_bot *b);
void ui_bot_settings_dialogs(cui_ctx *ui);               /* "turn auto mode on?", "delete it?" */
void ui_bot_settings_open(int64_t bot);                  /* botpage.c: its page, on its settings */
void ui_bot_settings_test(bool more_open, bool auto_ask, bool del_ask);
void ui_bot_settings_test_bottom(void);
bool ui_bot_settings_test_save(int64_t bot, const char *name, const char *persona);
bool ui_bot_settings_test_look(int64_t bot, bool on);
void ui_bot_page_test_new_main(int64_t bot);
char ui_bot_page_test_drew(void);
int ui_bot_page_test_moving(void);                       /* frames its panel was on its way since asked */
const char *ui_bot_run_status_text(int status);
int ui_thread_list_test_bot_rows(void);
int ui_thread_list_test_bot_card(void);
int ui_bots_count(void);                                 /* threadlist.c: the sidebar's bots */
int ui_bots_waiting(void);                               /* what waits for the owner across them */
float ui_bots_height(int most_rows);                     /* the list's height: its rows (at most most_rows) or the card */
void ui_bots_list(cui_ctx *ui);                          /* the rows (or the card), scrolled in the section's height; the header is the caller's */
void ui_bots_new(void);                  /* threadlist.c, self test: the Bots section's card drawn since asked */                  /* threadlist.c, self test: bot rows drawn since asked */          /* bots.c: an automation run's status in words */
void ui_bot_memory_panel(cui_ctx *ui, int64_t bot);     /* the bot page's "Memory" */
bool ui_bot_memory_test(int64_t bot, int *facts, int *pending, int *history);   /* self test */
int64_t ui_bot_memory_test_row(int which, int i);       /* 0 a pending line's id, 1 a change's */
void ui_bot_memory_test_send(int op, int64_t row, const char *s1, const char *s2);
bool ui_term_setup(int64_t root, char *cmd, size_t cap, bool *wait, bool *agreed);   /* termpanel.c: run.json's worktree.setup */
void ui_term_setup_agree(int64_t root, const char *cmd);
void ui_setup_dialog(cui_ctx *ui);                       /* actions.c: asked before a new worktree runs it */
void ui_auto_dialog(cui_ctx *ui);                        /* composer.c: "allowed by YCode" confirmed (batch 15 AA2) */
bool ui_auto_test_asked(void);                           /* self test: its confirmation open */
void ui_auto_test_agree(void);                           /* self test: confirmed */
void ui_auto_click(ui_thread *t);                        /* its item clicked (the mode menu, the request card's ▾): off, or on after the confirmation */
bool ui_auto_offered(const ui_thread *t);                /* offered for this thread's agent (ACP agents) */
void ui_auto_test_menu(bool open);                       /* self test: the mode chip's menu opened */
const char *ui_default_agent(void);                      /* actions.c: a new thread's agent when the draft names none */
void ui_setup_test_agree(void);
bool ui_setup_test_asked(void);
void ui_conflicts_open(int64_t root, const char *path);   /* history.c (F7): a file's conflicts, resolved one by one */
void ui_conflicts_dialog(cui_ctx *ui);
int ui_conflicts_test_built(void);
void ui_history_open(int64_t root);                     /* the recent commits, one's patch */
void ui_history_dialog(cui_ctx *ui);
int ui_history_test(int *patch_lines);
int ui_history_test_merges(void);
void ui_history_test_show(int i);
int ui_history_test_stashes(void);   /* self test: F7's stashes listed last frame */
void ui_history_test_stash(int op, const char *ref);   /* self test: CMD_GIT_STASH as its buttons send it */
void ui_history_test_show_ref(const char *ref);   /* self test: a stash's patch shown */

void ui_thread_list_counts(int *waiting, int *running, int *review);  /* what waits for you, runs, waits for review (the panel's header) */
void ui_thread_list_test_open(int64_t thread);          /* self test: the thread's row as clicked */
void ui_thread_list_test_answer(int64_t thread);        /* self test: the thread's row answers allow once */
void ui_thread_list_test_hover(int64_t thread);         /* self test: the thread's row drawn hovered (0 none) */
int ui_thread_list_test_answered(void);
float ui_sidebar_test_threads_height(void);             /* the threads panel's list height last frame, 0 closed */   /* view.c: ⌘\\ */
/* ---- go to definition, usages (nav.c), shown in the quick open card ---- */
void ui_nav_find(cui_ctx *ui, bool usages);      /* F12, shift F12: the name under the caret */
bool ui_nav_shown(void);
int ui_nav_count(void);                          /* results now */
void ui_nav_choose(int i);                       /* go to result i */
const char *ui_nav_title(void);
typedef struct { const char *path; int line, col, len; const char *text; bool here; } ui_nav_hit;
bool ui_nav_hit_at(int i, ui_nav_hit *h);
void ui_nav_close(void);
bool ui_nav_running(void);                /* the project's hits may still come (self test) */
void ui_nav_frame(void);                  /* the caret's line, -1 no document */
void ui_icon_symbol(cui_ctx *ui, float x, float y, int kind, cui_color c);   /* fileicons.c: the outline's marks */   /* the editor takes the keyboard when it next draws */
float ui_line_top(cui_ctx *ui, cui_font font, float size, float y, float lh);   /* fonts.c: Winc's code line placement */
void ui_show_files(int64_t root);                 /* opens the panel on the files tab */

const char *ui_lang_for(const char *path);       /* code highlighting by file extension */

bool ui_thread_busy(const ui_thread *t);

/* ---- fonts (fonts.c) ---- */

void ui_fonts_install(cui_ctx *ui);              /* once, after the window opens */
void ui_fonts_release(void);                     /* after the window is gone */
void ui_fonts_frame(cui_ctx *ui);                /* each frame before it is built: fonts for missing characters */
const char *ui_fonts_chinese(int medium);        /* the face in use, "" when none */
/* the editor's and the terminal's fonts (settings editor.fontFamily, terminal.fontFamily): family "" the default
 * (the system's code font; for the terminal the editor's). path and face: where it was last found; when that
 * no longer holds it, the installed families are looked through, and where it is now is written to found. */
enum { UI_FONT_CODE, UI_FONT_TERM };
enum { UI_FONT_OK, UI_FONT_PENDING, UI_FONT_MISSING, UI_FONT_FULL };   /* PENDING: the installed families still being listed */
int ui_fonts_use(cui_ctx *ui, int slot, const char *family, const char *path, int face, char *found, size_t found_cap, int *found_face);
int ui_fonts_status(int slot);
const char *ui_fonts_default_family(void);       /* the system's code font's family, "" CUI's own */
extern cui_font ui_term_face;                    /* what the terminal draws with */
/* fontlist.c: the font families installed here (system and user font folders), scanned on a thread of the window's own */
typedef struct { const char *name, *path; int face; bool mono; } ui_font_family;
void ui_font_families_scan(void);                /* starts a scan unless one runs or the last ended under a minute ago */
const ui_font_family *ui_font_families(int *n, bool *scanning);   /* sorted by name; NULL before the first scan ends */
const ui_font_family *ui_font_family_find(const char *name);       /* in the last scan, case-insensitively */
void ui_font_families_release(void);
typedef struct {
    int loaded;              /* faces loaded, the Chinese ones too */
    int found, missed;       /* characters a font was loaded for, and those no font has */
    double seconds, slowest; /* spent looking fonts up: in all, and in the slowest frame */
} ui_font_stats;
void ui_fonts_stats(ui_font_stats *s);

#endif
