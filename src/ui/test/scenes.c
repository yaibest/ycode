/* The website's scenes (research/ycode-官网设计.html 13): YCODE_SCENE=<name>, with YCODE_SELFTEST set (a self test's
 * window: hidden, the core in process, no tray, the language from YCODE_LANG, the theme from YCODE_DARK), runs one
 * scene instead of the self test's steps. A scene is a list of steps: put the window in a state, move the pointer
 * as a person would, start and stop the recording (record.c), take shots (YCODE_SHOT_DIR), and quit.
 *
 * Shots wait until the window is complete: no resource the last frame used waits for data (ui_res_pending) for
 * READY_QUIET seconds running, so no placeholder is in a picture. A wait that gives up says so and goes on (a scene
 * is not a test: the picture still tells what was wrong).
 *
 * Made for the demo environment (tools/site/demo-env.sh): thread ids are those of tools/site/demo-threads.json,
 * points are for a 1440 x 900 window (YCODE_WINDOW). tools/site/promo.py supplies its own mock projects and dimensions. */
#include "ui/test/selftest.h"
#include "ui/ui_internal.h"
#include "ui/model.h"
#include "proto/link.h"
#include "client/res.h"
#include <math.h>
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define READY_QUIET 0.6     /* seconds with nothing waiting for data before a shot */
#define READY_LIMIT 20.0    /* given up on after this: the shot is taken anyway, and said so */

enum {
    S_END = 0,
    S_LAYOUT,      /* i: LAYOUT_* */
    S_THREAD,      /* i: the thread to select */
    S_FILE,        /* s: a path in the selected thread's folder, opened in a tab */
    S_READY,       /* wait until complete */
    S_WAIT,        /* v: seconds */
    S_MOVE,        /* x, y: where to (points), v: seconds the move takes (eased) */
    S_DOCK,        /* i: slot, or -1 for the composer handle; x/y: offset from its centre */
    S_BUTTON,      /* i: left button held (1) or released (0) */
    S_CLICK,
    S_SCROLL,      /* y: lines a second down (negative: up), v: for how long; at the pointer */
    S_TYPE,        /* s: typed, a character every v seconds */
    S_KEY,         /* i: cui_key, x: modifiers */
    S_REC,         /* i: 1 start, 0 pause */
    S_SHOT,        /* s: the name */
    S_SIDEBAR,     /* i: 1 shown, 0 hidden */
    S_NEW,         /* s: a project's name; m / me: the first message (Chinese, English); i: 1 in a worktree. Not selected */
    S_PICK,        /* s: a project's name: its newest thread selected */
    S_PROJECT,     /* s: a project's name: opened (its first thread running, else its page) */
    S_IDLE,        /* wait until the selected thread's turn has ended */
    S_ASKED,       /* wait until the selected thread asks for an approval */
    S_ALLOW,       /* the selected thread's approvals given (as its card's "allow" does) */
    S_PREF,        /* i: PREF_*, x: its value */
    S_THEME,       /* s: a theme's id ("" the built-in) for the look i (1 dark, 0 light) */
    S_SETTINGS,    /* i: the page (-1 closes nothing: the last one shown) */
    S_TERM,        /* the selected thread's folder's terminal shown or hidden */
    S_VIEW,        /* i: VIEW_*: the sidebar's view, shown */
    S_MODE,        /* i: FILE_MODE_*: the active tab's (a Markdown file's source, split, preview) */
    S_BOT,         /* s: a new bot's name, m / me: who it is; waits for its home, then its page opened */
    S_AUTOMATION,  /* the newest bot's automation: s its schedule (cron), m / me its prompt */
    S_NOTE,        /* m / me: a note on the diff's selected change (as the editor would save it) */
    S_NOTES_SEND,  /* the diff's notes sent to its thread */
};

typedef struct { int op; int i; float x, y, v; const char *s, *m, *me; float xe; const char *agent; } scene_step;   /* xe: S_MOVE's x in English, where a label's width moves it */
typedef struct { const char *name; const scene_step *steps; } scene;

/* ---- the scenes ---- */

#define T_POLISH 139   /* "打磨 Dock 和侧栏的样式": 19 turns, pictures pasted */
#define T_LONG 66      /* the longest: 1,212 items */

static const scene_step layout_a[] = {
    { S_LAYOUT, LAYOUT_IDE }, { S_THREAD, T_POLISH }, { S_FILE, .s = "src/ui/layout/presets.c" }, { S_READY },
    { S_SHOT, .s = "layout-a" }, { S_END } };
static const scene_step layout_c[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_THREAD, T_POLISH }, { S_READY }, { S_SHOT, .s = "layout-c" }, { S_END } };
static const scene_step layout_bench[] = {
    { S_LAYOUT, LAYOUT_BENCH }, { S_THREAD, T_POLISH }, { S_FILE, .s = "src/ui/layout/presets.c" }, { S_READY },
    { S_SHOT, .s = "layout-bench" }, { S_END } };
/* video: the three layouts in turn, the pointer resting on the conversation */
static const scene_step layouts_video[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_THREAD, T_POLISH }, { S_READY }, { S_MOVE, .x = 900, .y = 450, .v = 0.01f }, { S_REC, 1 },
    { S_WAIT, .v = 1.2f }, { S_LAYOUT, LAYOUT_BENCH }, { S_FILE, .s = "src/ui/layout/presets.c" }, { S_WAIT, .v = 2.2f },
    { S_LAYOUT, LAYOUT_IDE }, { S_WAIT, .v = 2.2f }, { S_LAYOUT, LAYOUT_THREAD }, { S_WAIT, .v = 1.6f }, { S_END } };
/* video: a long conversation scrolled fast, both ways: nothing waits, nothing blank */
static const scene_step long_scroll[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_THREAD, T_LONG }, { S_READY }, { S_MOVE, .x = 760, .y = 120, .v = 0.01f }, { S_REC, 1 },
    { S_MOVE, .x = 760, .y = 430, .v = 0.6f }, { S_SCROLL, .y = 90, .v = 2.5f }, { S_WAIT, .v = 0.4f }, { S_SCROLL, .y = -160, .v = 2.0f },
    { S_WAIT, .v = 0.6f }, { S_END } };

/* video: a whole turn, from typing the request to the tests passing (the mock's "coupon" script, tools/site/demo-scripts.json) */
static const scene_step turn_video[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_PROJECT, .s = "acme-shop" }, { S_READY }, { S_MOVE, .x = 1000, .y = 600, .v = 0.01f }, { S_REC, 1 },
    { S_WAIT, .v = 0.6f }, { S_MOVE, .x = 640, .y = 797, .v = 0.7f }, { S_CLICK }, { S_WAIT, .v = 0.3f },
    { S_TYPE, .m = "给结账页加优惠码输入，校验走现有的 /api/coupons，写测试。", .me = "Add a coupon code field to checkout, checked with the existing /api/coupons, with tests.", .v = 0.06f },
    { S_WAIT, .v = 0.5f }, { S_KEY, CUI_KEY_ENTER }, { S_MOVE, .x = 1000, .y = 560, .v = 0.8f }, { S_ASKED }, { S_WAIT, .v = 1.0f },
    { S_SHOT, .s = "turn-asked" }, { S_MOVE, .x = 1192, .y = 830, .v = 0.8f }, { S_WAIT, .v = 0.3f }, { S_CLICK }, { S_ALLOW },
    { S_MOVE, .x = 1330, .y = 620, .v = 0.9f }, { S_IDLE }, { S_WAIT, .v = 2.5f }, { S_SHOT, .s = "turn-done" }, { S_END } };

/* the other projects at work, each in one of the Dock's states (the mock's scripts): set going, not selected */
#define FOUR_AT_WORK \
    { S_NEW, .s = "acme-shop", .m = "重构购物车的状态管理", .me = "Refactor the cart's state" }, \
    { S_NEW, .s = "tern", .m = "发布 0.4，先空跑一次", .me = "Release 0.4, a dry run first" }, \
    { S_NEW, .s = "atlas-api", .m = "压测一下 /healthz", .me = "Load-test /healthz" }, \
    { S_NEW, .s = "quill", .m = "给 render 补上类型标注和文档", .me = "Add type hints and a docstring to render" }, \
    { S_WAIT, .v = 5.0f }

/* video: the Dock beside the workbench's sidebar: the projects' states, the hover cards, one gone to */
static const scene_step dock_video[] = {
    { S_LAYOUT, LAYOUT_BENCH }, { S_PREF, PREF_DOCK_BENCH, .x = 0 }, { S_THREAD, T_POLISH }, FOUR_AT_WORK, { S_READY },
    { S_MOVE, .x = 300, .y = 600, .v = 0.01f }, { S_REC, 1 }, { S_WAIT, .v = 0.8f },
    { S_MOVE, .x = 26, .y = 108, .v = 0.8f }, { S_WAIT, .v = 1.4f },
    { S_MOVE, .x = 26, .y = 155, .v = 0.4f }, { S_WAIT, .v = 1.6f }, { S_SHOT, .s = "dock-card" },
    { S_MOVE, .x = 26, .y = 201, .v = 0.4f }, { S_WAIT, .v = 1.4f },
    { S_MOVE, .x = 26, .y = 247, .v = 0.4f }, { S_WAIT, .v = 1.4f },
    { S_MOVE, .x = 26, .y = 155, .v = 0.5f }, { S_WAIT, .v = 0.4f }, { S_CLICK }, { S_WAIT, .v = 2.5f }, { S_SHOT, .s = "dock-waiting" }, { S_END } };
/* video: the bottom Dock: its handle, the icons growing under the pointer */
static const scene_step dock_bottom_video[] = {
    { S_LAYOUT, LAYOUT_BENCH }, { S_PREF, PREF_DOCK_BENCH, .x = 1 }, { S_THREAD, T_POLISH }, FOUR_AT_WORK, { S_READY },
    { S_MOVE, .x = 900, .y = 600, .v = 0.01f }, { S_REC, 1 }, { S_WAIT, .v = 0.6f },
    { S_MOVE, .x = 720, .y = 886, .v = 0.9f }, { S_WAIT, .v = 0.8f }, { S_SHOT, .s = "dock-bottom" },
    { S_MOVE, .x = 560, .y = 840, .v = 0.6f }, { S_MOVE, .x = 880, .y = 840, .v = 2.4f }, { S_MOVE, .x = 640, .y = 840, .v = 1.6f },
    { S_WAIT, .v = 1.2f }, { S_MOVE, .x = 900, .y = 500, .v = 0.8f }, { S_WAIT, .v = 1.0f }, { S_END } };
/* not for the site (12-11): the Dock with projects at several things at once, to look at by hand (YCODE_SELFTEST_SHOW):
 * acme-shop running, waiting and to review; quill running and to review; tern running and waiting (its error under the
 * waiting); atlas-api running, an error, not seen; lumen-docs running; pixel-notes not seen. Then it waits an hour */
static const scene_step dock_mix[] = {
    { S_LAYOUT, LAYOUT_BENCH }, { S_PREF, PREF_DOCK_BENCH, .x = 1 }, { S_THREAD, T_POLISH },
    { S_NEW, .s = "acme-shop", .m = "重构购物车的状态管理", .me = "Refactor the cart's state" },
    { S_NEW, .s = "acme-shop", .m = "迁移到 pnpm", .me = "Move to pnpm" },
    { S_NEW, .s = "acme-shop", .m = "发布 0.4，先空跑一次", .me = "Release 0.4, a dry run first" },
    { S_NEW, .s = "quill", .m = "给 render 补上类型标注和文档", .me = "Add type hints and a docstring to render" },
    { S_NEW, .s = "quill", .m = "重构购物车的状态管理", .me = "Refactor the cart's state" },
    { S_NEW, .s = "tern", .m = "重构购物车的状态管理", .me = "Refactor the cart's state" },
    { S_NEW, .s = "tern", .m = "发布 0.4，先空跑一次", .me = "Release 0.4, a dry run first" },
    { S_NEW, .s = "tern", .m = "压测一下 /healthz", .me = "Load-test /healthz" },
    { S_NEW, .s = "atlas-api", .m = "重构购物车的状态管理", .me = "Refactor the cart's state" },
    { S_NEW, .s = "atlas-api", .m = "压测一下 /healthz", .me = "Load-test /healthz" },
    { S_NEW, .s = "atlas-api", .m = "写一下今天的站会", .me = "Write today's standup" },
    { S_NEW, .s = "lumen-docs", .m = "重构购物车的状态管理", .me = "Refactor the cart's state" },
    { S_NEW, .s = "pixel-notes", .m = "写一下今天的站会", .me = "Write today's standup" },
    { S_WAIT, .v = 3600 }, { S_END } };
/* video: a turn's changes from its row (the coupon turn, allowed), then "back to here" pointed at */
static const scene_step checkpoint_video[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_NEW, .s = "acme-shop", .m = "给结账页加优惠码输入", .me = "Add a coupon code field" }, { S_WAIT, .v = 1.0f },
    { S_PICK, .s = "acme-shop" }, { S_ASKED }, { S_ALLOW }, { S_IDLE }, { S_READY }, { S_MOVE, .x = 1100, .y = 640, .v = 0.01f }, { S_REC, 1 },
    { S_WAIT, .v = 0.6f }, { S_MOVE, .x = 841, .y = 96, .v = 0.9f }, { S_WAIT, .v = 0.3f }, { S_CLICK }, { S_READY }, { S_WAIT, .v = 2.2f },
    { S_SHOT, .s = "turn-diff" }, { S_MOVE, .x = 929, .y = 96, .v = 0.9f }, { S_WAIT, .v = 1.8f }, { S_MOVE, .x = 1000, .y = 500, .v = 0.8f },
    { S_WAIT, .v = 0.6f }, { S_END } };
/* video: a note on a change in the turn's diff, sent to the agent, which acts on it ("annotate" script) */
static const scene_step annotate_video[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_NEW, .s = "acme-shop", .m = "给结账页加优惠码输入", .me = "Add a coupon code field" }, { S_WAIT, .v = 1.0f },
    { S_PICK, .s = "acme-shop" }, { S_ASKED }, { S_ALLOW }, { S_IDLE }, { S_READY }, { S_MOVE, .x = 841, .y = 96, .v = 0.01f }, { S_CLICK },
    { S_READY }, { S_WAIT, .v = 1.0f }, { S_MOVE, .x = 1000, .y = 500, .v = 0.01f }, { S_REC, 1 }, { S_WAIT, .v = 0.5f },
    { S_MOVE, .x = 1290, .y = 230, .v = 0.9f }, { S_CLICK }, { S_WAIT, .v = 0.8f },
    { S_NOTE, .m = "code 为空时不用请求接口，先判断一下", .me = "No need to call the API for an empty code; check it first" }, { S_WAIT, .v = 1.5f },
    { S_SHOT, .s = "annotate" }, { S_NOTES_SEND }, { S_MOVE, .x = 700, .y = 500, .v = 0.9f }, { S_IDLE }, { S_READY }, { S_WAIT, .v = 2.0f },
    { S_SHOT, .s = "annotate-done" }, { S_END } };
/* a thread in a worktree of its own, done; then Settings > Storage */
static const scene_step worktree[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_NEW, .s = "acme-shop", .i = 1, .m = "迁移到 pnpm", .me = "Move to pnpm" }, { S_WAIT, .v = 1.0f },
    { S_PICK, .s = "acme-shop" }, { S_IDLE }, { S_READY }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "worktree-thread" },
    { S_SETTINGS, SET_PAGE_STORAGE }, { S_READY }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "settings-storage" }, { S_END } };
/* the editor: a Markdown file and its preview (a Mermaid diagram), then a C file split beside another */
static const scene_step editor[] = {
    { S_LAYOUT, LAYOUT_IDE }, { S_THREAD, T_POLISH }, { S_FILE, .s = "README.md", .m = "lumen-docs" }, { S_READY }, { S_MODE, FILE_MODE_SPLIT },
    { S_READY }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "editor-markdown" },
    { S_FILE, .s = "src/ui/layout/presets.c" }, { S_READY }, { S_KEY, CUI_KEY_BACKSLASH, .x = CUI_MOD_SUPER }, { S_WAIT, .v = 0.5f },
    { S_FILE, .s = "src/ui/layout/split.c" }, { S_READY }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "editor-split" }, { S_END } };
/* the terminal under the editor, a command run in it */
static const scene_step terminal[] = {
    { S_LAYOUT, LAYOUT_IDE }, { S_THREAD, T_POLISH }, { S_FILE, .s = "src/ui/layout/presets.c" }, { S_READY }, { S_TERM }, { S_WAIT, .v = 2.0f },
    { S_TYPE, .s = "git log --oneline --graph -12", .v = 0.03f }, { S_KEY, CUI_KEY_ENTER }, { S_WAIT, .v = 1.5f }, { S_SHOT, .s = "terminal" }, { S_END } };
/* Git: the changes a turn left (the coupon script's, allowed), the Git view */
static const scene_step git[] = {
    { S_LAYOUT, LAYOUT_IDE }, { S_NEW, .s = "acme-shop", .m = "给结账页加优惠码输入", .me = "Add a coupon code field" }, { S_WAIT, .v = 1.0f },
    { S_PICK, .s = "acme-shop" }, { S_ASKED }, { S_ALLOW }, { S_IDLE }, { S_VIEW, VIEW_GIT }, { S_READY }, { S_WAIT, .v = 1.0f },
    { S_SHOT, .s = "git-view" }, { S_END } };
/* the command palette, the settings window, searching the threads' words */
static const scene_step palette[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_THREAD, T_POLISH }, { S_READY }, { S_KEY, CUI_KEY_P, .x = CUI_MOD_SUPER | CUI_MOD_SHIFT }, { S_WAIT, .v = 0.8f },
    { S_SHOT, .s = "palette" }, { S_END } };
static const scene_step settings[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_THREAD, T_POLISH }, { S_READY }, { S_SETTINGS, SET_PAGE_APPEARANCE }, { S_READY }, { S_WAIT, .v = 1.0f },
    { S_SHOT, .s = "settings" }, { S_END } };
static const scene_step search[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_THREAD, T_POLISH }, { S_READY }, { S_MOVE, .x = 150, .y = 257, .v = 0.01f }, { S_CLICK },
    { S_TYPE, .m = "动画", .me = "animation", .v = 0.08f }, { S_READY }, { S_WAIT, .v = 1.2f }, { S_SHOT, .s = "search-threads" }, { S_END } };
/* the same window in each theme: tools/site/media.sh tiles them into one picture */
static const scene_step themes[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_THREAD, T_POLISH }, { S_READY },
    { S_PREF, PREF_THEME, .x = 1 }, { S_THEME, 1, .s = "" }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "theme-1-night" },
    { S_THEME, 1, .s = "dusk" }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "theme-2-dusk" },
    { S_THEME, 1, .s = "harbor" }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "theme-3-harbor" },
    { S_PREF, PREF_THEME, .x = 0 }, { S_THEME, 0, .s = "" }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "theme-4-day" },
    { S_THEME, 0, .s = "paper" }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "theme-5-paper" },
    { S_THEME, 0, .s = "meadow" }, { S_WAIT, .v = 1.0f }, { S_SHOT, .s = "theme-6-meadow" }, { S_END } };

/* Settings > Usage: the demo home's session logs (tools/site/demo-usage.py), indexed by the core */
static const scene_step usage[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_THREAD, T_POLISH }, { S_READY }, { S_SETTINGS, SET_PAGE_USAGE }, { S_WAIT, .v = 4.0f }, { S_READY },
    { S_MOVE, .x = 556, .y = 237, .v = 0.01f, .xe = 608 }, { S_CLICK }, { S_MOVE, .x = 1300, .y = 700, .v = 0.01f }, { S_READY },
    { S_WAIT, .v = 1.5f }, { S_SHOT, .s = "usage" }, { S_END } };

/* a bot: made, an automation each weekday morning, asked once on its page */
static const scene_step bot[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_THREAD, T_POLISH }, { S_READY },
    { S_BOT, .s = "standup", .m = "你是团队的值班助手：每天早上汇总各项目昨天的提交、没合并的分支和失败的测试，简短、只说要紧的。",
      .me = "You are the team's on-call helper: each morning, sum up yesterday's commits, unmerged branches and failing tests across the projects; brief, only what matters." },
    { S_AUTOMATION, .s = "0 9 * * 1-5", .m = "汇总昨天各项目的情况", .me = "Sum up yesterday across the projects" }, { S_READY }, { S_WAIT, .v = 1.0f },
    { S_MOVE, .x = 700, .y = 797, .v = 0.01f }, { S_CLICK }, { S_TYPE, .m = "今天站会讲什么？", .me = "What's for standup today?", .v = 0.05f },
    { S_KEY, CUI_KEY_ENTER }, { S_WAIT, .v = 1.0f }, { S_IDLE }, { S_READY }, { S_WAIT, .v = 1.5f }, { S_SHOT, .s = "bot" }, { S_END } };

/* tools/site/promo.py starts with a clean database, then makes these projects. */
static const scene_step promo_init[] = { { S_END } };
static const scene_step promo_dock[] = {
    { S_LAYOUT, LAYOUT_IDE }, { S_PREF, PREF_DOCK_IDE, .x = 2 }, { S_PREF, PREF_DOCK_AT, .x = 1 },
    { S_PREF, PREF_DOCK_TILES, .x = 2 }, { S_PREF, PREF_NOTIFY, .x = 0 }, { S_SIDEBAR, 0 }, { S_WAIT, .v = 0.55f },
    { S_NEW, .s = "Design", .m = "Polish the color palette" },
    { S_NEW, .s = "API", .m = "Optimize the cache" },
    { S_NEW, .s = "Storefront", .m = "Add product filters" },
    { S_NEW, .s = "Storefront", .m = "Refactor the cart" },
    { S_NEW, .s = "Storefront", .m = "Run checkout tests" },
    { S_NEW, .s = "Docs", .m = "Update the API guide", .agent = "codex-cli" },
    { S_NEW, .s = "Mobile", .m = "Build the sign-in screen" },
    { S_WAIT, .v = 2 }, { S_PICK, .s = "Design" }, { S_IDLE }, { S_WAIT, .v = 0.55f },
    { S_DOCK, -1, .x = 150, .y = 36, .v = 0.1f }, { S_REC, 1 },
    { S_SHOT, .s = "handle" }, { S_WAIT, .v = 0.75f }, { S_DOCK, -1, .v = 0.84f }, { S_WAIT, .v = 0.56f },
    { S_SHOT, .s = "open" }, { S_DOCK, 0, .v = 0.56f },
    { S_BUTTON, 1 }, { S_DOCK, 4, .y = -21, .v = 1.19f }, { S_SHOT, .s = "lift" }, { S_WAIT, .v = 0.12f },
    { S_BUTTON, 0 }, { S_WAIT, .v = 0.065f }, { S_DOCK, 1, .x = 25, .v = 0.68f }, { S_WAIT, .v = 1.4f },
    { S_SHOT, .s = "card" }, { S_WAIT, .v = 1.5f },
    { S_DOCK, 1, .y = -208, .v = 0.89f }, { S_WAIT, .v = 0.23f }, { S_SHOT, .s = "row" },
    { S_CLICK }, { S_WAIT, .v = 0.84f }, { S_SHOT, .s = "approval" },
    { S_MOVE, .x = 808, .y = 571, .v = 1.03f }, { S_WAIT, .v = 0.34f }, { S_CLICK },
    { S_WAIT, .v = 1.65f }, { S_SHOT, .s = "done" }, { S_END }
};

/* A second take with the conversation and editor in view. In the middle of
 * the take the clock stops while the scripted agent writes the checkout files. */
static const scene_step promo_work[] = {
    { S_LAYOUT, LAYOUT_THREAD }, { S_PREF, PREF_NOTIFY, .x = 0 }, { S_PREF, PREF_DOCK_TILES, .x = 2 },
    { S_WAIT, .v = 0.6f }, { S_PROJECT, .s = "Storefront" }, { S_WAIT, .v = 1 },
    { S_MOVE, .x = 647, .y = 798, .v = 0.05f }, { S_CLICK }, { S_REC, 1 },
    { S_TYPE, .s = "Add a coupon code field to checkout and write tests.", .v = 0.044f },
    { S_WAIT, .v = 0.6f }, { S_SHOT, .s = "prompt" }, { S_KEY, CUI_KEY_ENTER }, { S_WAIT, .v = 0.25f },
    { S_REC, 0 }, { S_ASKED }, { S_ALLOW }, { S_IDLE }, { S_WAIT, .v = 0.6f }, { S_SHOT, .s = "before" },
    { S_MOVE, .x = 699, .y = 295, .v = 0.05f }, { S_REC, 1 },
    { S_MOVE, .x = 833, .y = 96, .v = 0.75f }, { S_WAIT, .v = 0.2f }, { S_CLICK },
    { S_WAIT, .v = 1.2f }, { S_SHOT, .s = "diff" }, { S_MOVE, .x = 1290, .y = 230, .v = 0.86f },
    { S_CLICK }, { S_WAIT, .v = 0.4f }, { S_NOTE, .m = "If the code is blank, skip the request." },
    { S_WAIT, .v = 0.65f }, { S_SHOT, .s = "note" },
    { S_MOVE, .x = 1366, .y = 68, .v = 0.72f }, { S_CLICK }, { S_WAIT, .v = 0.34f }, { S_REC, 0 },
    { S_WAIT, .v = 1 }, { S_IDLE }, { S_WAIT, .v = 0.7f }, { S_SHOT, .s = "reviewed" },
    { S_LAYOUT, LAYOUT_BENCH }, { S_PREF, PREF_DOCK_BENCH, .x = 0 }, { S_FILE, .s = "src/checkout/useCoupon.ts" },
    { S_WAIT, .v = 1.1f }, { S_SHOT, .s = "workspace" },
    { S_LAYOUT, LAYOUT_IDE }, { S_FILE, .s = "src/checkout/useCoupon.ts" }, { S_WAIT, .v = 1 }, { S_SHOT, .s = "editor" },
    { S_TERM }, { S_WAIT, .v = 1.2f }, { S_TYPE, .s = "PS1='Storefront > '; clear", .v = 0.01f }, { S_KEY, CUI_KEY_ENTER }, { S_WAIT, .v = 0.3f },
    { S_TYPE, .s = "git status --short", .v = 0.018f },
    { S_KEY, CUI_KEY_ENTER }, { S_WAIT, .v = 0.7f }, { S_SHOT, .s = "terminal" },
    { S_TERM }, { S_VIEW, VIEW_GIT }, { S_WAIT, .v = 0.8f }, { S_SHOT, .s = "git" },
    { S_PREF, PREF_THEME, .x = 0 }, { S_WAIT, .v = 0.8f }, { S_SHOT, .s = "day" }, { S_END }
};

static const scene SCENES[] = {
    { "promo-work", promo_work },
    { "promo-init", promo_init }, { "promo-dock", promo_dock },
    { "annotate-video", annotate_video },
    { "bot", bot },
    { "usage", usage },
    { "dock-video", dock_video }, { "dock-mix", dock_mix }, { "dock-bottom-video", dock_bottom_video }, { "checkpoint-video", checkpoint_video },
    { "worktree", worktree }, { "editor", editor }, { "terminal", terminal }, { "git", git }, { "palette", palette },
    { "settings", settings }, { "search", search }, { "themes", themes },
    { "turn-video", turn_video },
    { "layout-a", layout_a }, { "layout-c", layout_c }, { "layout-bench", layout_bench },
    { "layouts-video", layouts_video }, { "long-scroll", long_scroll },
};

/* ---- running one ---- */

static bool english(void) { const char *l = getenv("YCODE_LANG"); return l && !strncmp(l, "en", 2); }

/* a step's text in the window's language: m (Chinese) or me (English), else s */
static const char *text_of(const scene_step *s) { return english() && s->me ? s->me : s->m ? s->m : s->s ? s->s : ""; }

static const ui_project *project_named(const char *name) {
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].name && !strcmp(M.projects[i].name, name)) return &M.projects[i];
    return NULL;
}

static bool asks(const ui_thread *t) {
    for (int i = 0; t && i < t->nitems; i++) if (t->items[i].kind == IT_PERMISSION && !t->items[i].resolved) return true;
    return false;
}

static struct {
    const scene *sc;
    int at;                 /* the step */
    double step_t, quiet_since;
    float from_x, from_y, px, py, tx, ty;
    double now;
    int typed;
    bool started, warned, promo;
} D;

bool ui_scene_enabled(void) { const char *s = getenv("YCODE_SCENE"); return s && *s; }

static void step_done(void) { D.at++; D.step_t = D.now; D.typed = 0; D.quiet_since = 0; D.from_x = D.px; D.from_y = D.py; }

static int ch_len(const char *p) { size_t n = yc_utf8_ceil(p, strlen(p), 1); return n ? (int)n : 1; }   /* the character at p, in bytes */

static float ease(float k) { return k < 0 ? 0 : k > 1 ? 1 : k < 0.5f ? 4 * k * k * k : 1 - powf(-2 * k + 2, 3) / 2; }

/* Abort the take if a layout change caused a scripted gesture to miss. */
static bool promo_shot_ok(const char *name) {
    if (!strcmp(name, "row")) return ui_dock_test_bottom_card() && ui_dock_test_drags() == 1;
    ui_thread *t = model_thread(M.selected);
    if (!strcmp(name, "approval")) return asks(t);
    if (!strcmp(name, "done")) return t && !asks(t) && !ui_thread_busy(t);
    if (!strcmp(name, "reviewed")) {
        if (!t) return false;
        int total, sent, resolvable;
        ui_notes_test(t->id, t->root, &total, &sent, &resolvable);
        return total == 1 && sent == 1 && resolvable == 1;
    }
    return true;
}

void ui_scene_frame(cui_ctx *ui, cui_app *app) {
    if (!D.started) {
        D.started = true;
        const char *name = getenv("YCODE_SCENE");
        for (size_t i = 0; i < sizeof SCENES / sizeof SCENES[0]; i++) if (!strcmp(SCENES[i].name, name)) D.sc = &SCENES[i];
        if (!D.sc) { fprintf(stderr, "scene: no scene %s\n", name); cui_app_quit(app); return; }
        D.promo = D.sc->steps == promo_dock || D.sc->steps == promo_work;
        D.px = D.py = -1;
        fprintf(stderr, "scene: %s\n", name);
    }
    cui_request_wakeup(ui, 0);   /* a scene moves on every frame */
    if (!D.sc) return;
    /* At high DPI an encode can take longer than a frame. Keep pointer motion and
     * Dock animation on the same clock, even with the software renderer. */
    D.now = D.promo && ui_record_enabled() ? cui_time(ui) : yc_now();
    if (!D.step_t) D.step_t = D.now;
    const scene_step *s = &D.sc->steps[D.at];
    double el = D.now - D.step_t;
    switch (s->op) {
    case S_END:
        if (!D.warned) { D.warned = true; ui_record_set(false); fprintf(stderr, "scene: done\n"); }
        if (el > 0.2) cui_app_quit(app);   /* (the last shot written meanwhile) */
        return;
    case S_LAYOUT: if (ui_pref(PREF_LAYOUT) != s->i) ui_pref_set(PREF_LAYOUT, s->i); step_done(); break;
    case S_THREAD:
        if (model_thread(s->i)) { ui_select_thread(s->i); step_done(); }
        else if (el > READY_LIMIT) { fprintf(stderr, "scene: no thread %d\n", s->i); step_done(); }
        break;
    case S_FILE: {   /* in the project m names, else the selected thread's folder */
        ui_thread *t = model_thread(M.selected);
        const ui_project *p = s->m ? project_named(s->m) : NULL;
        int64_t root = p ? p->root : t ? t->root : 0;
        if (root) { ui_tab_open_file(root, s->s, false); step_done(); }
        else if (el > READY_LIMIT) { fprintf(stderr, "scene: no folder to open %s in\n", s->s); step_done(); }
        break;
    }
    case S_SIDEBAR: M.sidebar_shown = s->i != 0; step_done(); break;
    case S_READY:
        if (ui_res_pending(false) > 0 || el < 0.3) D.quiet_since = 0;
        else if (!D.quiet_since) D.quiet_since = D.now;
        if (D.quiet_since && D.now - D.quiet_since >= READY_QUIET) step_done();
        else if (el > READY_LIMIT) { fprintf(stderr, "scene: still %d waiting after %.0f s, going on\n", ui_res_pending(true), READY_LIMIT); step_done(); }
        break;
    case S_WAIT: if (el >= s->v) step_done(); break;
    case S_BUTTON: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, s->i != 0); step_done(); break;
    case S_DOCK:
    case S_MOVE: {
        /* Resolve once. Hover magnification shifts the slot under a moving pointer. */
        if (!D.typed) {
            D.tx = english() && s->xe > 0 ? s->xe : s->x;
            D.ty = s->y;
            if (s->op == S_DOCK) {
                cui_rect r = ui_dock_test_rect();
                float slots[16];
                bool handle = s->i < 0;
                if (handle ? !ui_dock_test_notch(&r) : (r.w <= 0 || ui_dock_test_slots(slots, 16) <= s->i)) {
                    if (el > 3) { fprintf(stderr, "scene: no Dock target %d\n", s->i); cui_app_quit(app); }
                    break;
                }
                D.tx += handle ? r.x + r.w / 2 : slots[s->i];
                D.ty += r.y + r.h / 2;
                fprintf(stderr, "scene: frame %ld target %d at %.1f %.1f\n", ui_record_frames(), s->i, D.tx, D.ty);
            }
            D.typed = 1;
        }
        if (D.from_x < 0) D.from_x = D.tx, D.from_y = D.ty;
        float k = s->v > 0 ? ease((float)(el / s->v)) : 1;
        if (s->op == S_DOCK && s->i >= 0 && s->v > 0) {
            float u = fminf(1, (float)el / s->v);
            k = u * u * (3 - 2 * u);
        }
        D.px = D.from_x + (D.tx - D.from_x) * k;
        D.py = D.from_y + (D.ty - D.from_y) * k;
        cui_input_mouse_move(ui, D.px, D.py);
        if (el >= s->v) step_done();
        break;
    }
    case S_CLICK:
        if (D.typed == 0) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); D.typed = 1; }
        else if (el > 0.08) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); step_done(); }
        break;
    case S_SCROLL:
        cui_input_scroll(ui, 0, -s->y * (float)cui_delta_time(ui));   /* (+dy scrolls up) */
        if (el >= s->v) step_done();
        break;
    case S_TYPE: {
        int want = s->v > 0 ? (int)(el / s->v) + 1 : 1 << 30;
        const char *p = text_of(s);
        int i = 0;
        while (*p && i < D.typed) { p += ch_len(p); i++; }   /* the characters typed so far */
        for (; *p && D.typed < want; D.typed++) {
            int n = ch_len(p);
            char ch[8] = { 0 };
            memcpy(ch, p, (size_t)n);
            cui_input_text(ui, ch);
            p += n;
        }
        if (!*p) step_done();
        break;
    }
    case S_NEW: {
        const ui_project *p = project_named(s->s);
        if (p && M.nagents) {
            yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
            m->project = p->id; m->s1 = yc_strdup(s->agent ? s->agent : "claude-code"); m->i1 = s->i;
            m->s2 = yc_strdup(text_of(s));
            yc_core_send(m);
            step_done();
        } else if (el > READY_LIMIT) { fprintf(stderr, "scene: no project %s\n", s->s); step_done(); }
        break;
    }
    case S_PICK: {
        const ui_project *p = project_named(s->s);
        for (int i = 0; p && i < M.nthreads; i++)   /* (newest first) */
            if (M.threads[i]->project == p->id) { ui_select_thread(M.threads[i]->id); step_done(); return; }
        if (el > READY_LIMIT) { fprintf(stderr, "scene: no thread in %s\n", s->s); step_done(); }
        break;
    }
    case S_PROJECT: {
        const ui_project *p = project_named(s->s);
        if (p) { ui_open_project(p->id); step_done(); }
        else if (el > READY_LIMIT) step_done();
        break;
    }
    case S_IDLE: {
        ui_thread *t = model_thread(M.selected);
        if (t && t->nitems && !ui_thread_busy(t) && el > 0.5) step_done();
        else if (el > 120) { fprintf(stderr, "scene: the turn did not end\n"); step_done(); }
        break;
    }
    case S_ASKED:
        if (asks(model_thread(M.selected))) step_done();
        else if (el > 60) { fprintf(stderr, "scene: no approval asked\n"); step_done(); }
        break;
    case S_ALLOW: {
        ui_thread *t = model_thread(M.selected);
        for (int i = 0; t && i < t->nitems; i++)
            if (t->items[i].kind == IT_PERMISSION && !t->items[i].resolved) {
                yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = t->id; m->seq = t->items[i].seq; m->s1 = selftest_pick_allow(t->items[i].input);
                yc_core_send(m);
                t->items[i].resolved = 1;
            }
        step_done();
        break;
    }
    case S_PREF: ui_pref_set(s->i, (int)s->x); step_done(); break;
    case S_THEME: ui_pref_set_theme(s->i != 0, s->s); step_done(); break;
    case S_SETTINGS: ui_settings_open(s->i); step_done(); break;
    case S_TERM: { ui_thread *t = model_thread(M.selected); if (t) ui_toggle_terminal(t->root); step_done(); break; }
    case S_VIEW: M.sidebar_view = s->i; M.sidebar_shown = true; step_done(); break;
    case S_MODE: { ui_tab *tab = ui_tab_active(); if (tab) tab->mode = s->i; step_done(); break; }
    case S_BOT: {
        const ui_bot *b = M.nbots ? &M.bots[M.nbots - 1] : NULL;
        if (!D.typed) { ui_bot_test_create(s->s, "claude-code", text_of(s)); D.typed = 1; }
        else if (b && !strcmp(b->name, s->s) && b->project > 0 && model_project(b->project)) { ui_bot_page_open(b->id); step_done(); }
        else if (el > READY_LIMIT) { fprintf(stderr, "scene: the bot was not made\n"); step_done(); }
        break;
    }
    case S_AUTOMATION: {
        const ui_bot *b = M.nbots ? &M.bots[M.nbots - 1] : NULL;
        if (b) {
            yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_doc_set_root(d, o);
            yyjson_mut_obj_add_int(d, o, "bot", b->id);
            yyjson_mut_obj_add_str(d, o, "name", english() ? "Morning standup" : "早上的站会");
            yyjson_mut_obj_add_str(d, o, "prompt", text_of(s));
            yyjson_mut_obj_add_str(d, o, "schedule", s->s);
            yyjson_mut_obj_add_int(d, o, "grace", 720);
            yyjson_mut_obj_add_bool(d, o, "enabled", true);
            yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
            m->s1 = yyjson_mut_write(d, 0, NULL);
            if (!m->s1) abort();
            yyjson_mut_doc_free(d);
            yc_core_send(m);
        }
        step_done();
        break;
    }
    case S_NOTE: ui_notes_test_add(text_of(s)); step_done(); break;
    case S_NOTES_SEND: ui_notes_test_send(); step_done(); break;
    case S_KEY: cui_input_key(ui, (cui_key)s->i, true, (int)s->x); cui_input_key(ui, (cui_key)s->i, false, (int)s->x); step_done(); break;
    case S_REC: ui_record_set(s->i != 0); step_done(); break;
    case S_SHOT:
        if (D.promo) {
            fprintf(stderr, "scene: shot %s %ld\n", s->s, ui_record_frames());
            if (!promo_shot_ok(s->s)) {
                fprintf(stderr, "scene: missed %s\n", s->s);
                cui_app_quit(app);
                return;
            }
        }
        selftest_shot(s->s); step_done(); break;
    }
}
