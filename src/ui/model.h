/* The UI thread's read model, built only from core events. */
#ifndef YC_MODEL_H
#define YC_MODEL_H

#include "proto/msg.h"
#include "proto/items.h"   /* yc_review */
#include "client/spaces.h"   /* YCS_NAME_CAP */
#include "syntax/lint.h"   /* yb_problem */
#include "base/util.h"
#include <cui/cui.h>
#include <stdbool.h>
#include <stdint.h>

/* an item of a thread: its index entry always (RK_ITEMS), its content while a view shows it (RK_PAGE,
 * or EV_ITEM as it changes) */
typedef struct {
    int seq, kind, status, resolved;
    yb_buf text;
    char *title, *input, *output;  /* output: a long tool output cut (out_full its whole length; RK_TOOLOUT) */
    char *detail;                 /* a tool's detail (core/agent/tooldetail.h, JSON): what views/toolview.c draws; NULL none */
    float height;                 /* last measured height, for virtualization; 0 none (then estimated) */
    uint64_t ver;                 /* the core's version of it: a page holding an older one is not used */
    uint32_t text_len, lines;     /* the index's: for a height before it is measured */
    uint32_t out_full;
    bool loaded;                  /* its content is here; else its entry only */
    unsigned built;               /* the chat's frame (ui_thread.chat_frame) it was built in last */
    bool waited;                  /* built as a placeholder, its content not here yet */
    double shown_at;              /* when its content came after that (cui_time): it fades in; 0 none */
    unsigned char own;            /* the tool of ycode's it called (client/owntool.h YC_OWN_*), 0 none: worked out as its content comes */
    bool handed;                  /* work handed to another conversation (a sub-agent, a thread started): with own, kept once worked out */
    unsigned char fold;           /* the chat's, each frame: in a run of tool calls folded into one row (chat.c FOLD_*) */
    bool gone;                    /* the chat's, each frame: left out by the tool-call density (PREF_TOOL_DENSITY); fold FOLD_HIDDEN */
    bool woken;                   /* the chat's, each frame: under the opened row of the turns the list of work woke it for (views/wokerow.c) */
    bool away;                    /* ... in the closed one, which needs nothing of it: a page of such ones only is not asked for */
    bool open;                    /* the chat's: a switch's note showing what was sent (G26) */
} ui_item;

typedef struct {
    char *value, *name;
    char *description;            /* the agent's words on it ("2x speed, increased usage"), NULL none */
} ui_choice;

typedef struct {
    char *id, *name, *category, *current;
    ui_choice *choices;
    const char **names;           /* choice names for cui_select */
    int nchoices, selected;
} ui_config;

/* one of the agent's commands (EV_COMMANDS), "/name" in the composer */
enum { UI_CMD_YCODE = 0, UI_CMD_BUILTIN, UI_CMD_PROJECT, UI_CMD_USER, UI_CMD_SKILL, UI_CMD_PLUGIN, UI_CMD_OTHER, UI_CMD_GROUPS };
typedef struct { char *name, *description, *hint; int group; } ui_command;

/* a sub-agent of the current turn, as EV_SUMMARY lists it (its row is the item seq) */
typedef struct {
    int seq, status, steps, tokens;   /* tokens 0: not known */
    int64_t thread;                   /* an errand's conversation (plan 26: it has no row, seq 0), 0 a sub-agent of the CLI's */
    double started, ended;            /* on yb_now's clock (the core's, R7); ended 0 while it runs */
    char *what, *step;                /* its row's title; the step it is on (or did last), "" none */
} ui_subagent;

/* a passage quoted into the composer (chat.c's Quote): its text, the item it came from and that item's turn */
typedef struct ui_tree ui_tree;   /* ui/trees.h */
typedef struct ui_quote { char *text; int seq; int turn; } ui_quote;

typedef struct {
    int64_t id, project;
    int64_t root;                 /* its folder's root: the key of the folder's resources (shared by threads on it) */
    char *title, *agent, *branch, *worktree;
    int status;
    ui_item *items;
    int nitems, cap;
    ui_config *configs;
    int nconfigs;
    int used, size;
    char *cost;
    int64_t spent_tokens, kids_tokens;   /* J54 (EV_USAGE): what its agents spent in all; the threads it started, in all */
    char *spent_usd, *kids_usd;          /* their money ("0.40": USD), NULL not said */
    int turns;                    /* turns with checkpoints */
    /* EV_SUMMARY: known without its items (they are here only while a view uses them: RK_ITEMS) */
    int pending;                  /* permission requests waiting */
    int item_count, turn_count;
    int speakers, speakers_at;    /* batch 8 J5: who asked its turns (the agent, its roles) among the loaded items; counted at nitems */
    int ask_seq;                  /* the oldest request waiting (its item), 0 none; its title, options (ACP JSON), detail's start */
    char *ask_title, *ask_options, *ask_detail;
    yc_review review;             /* the last turn's changes not accepted yet (turn 0 none): their counts, while "待验收" */
    bool unseen;                  /* 12-11 (EV_SUMMARY's YC_SUMMARY_UNSEEN): its last turn's end not looked at: "待验收" when idle */
    bool listed;                  /* plan 30 (EV_SUMMARY's YC_SUMMARY_LISTED): it does an item of a list of work, which says what comes of its turns */
    bool auto_approve;            /* batch 15 AA (EV_SUMMARY's YC_SUMMARY_AUTO): YCode answers its requests; a draft's: sent as "_auto" */
    int auto_count;               /* how many it answered so (YC_SUMMARY_AUTO_SHIFT) */
    char *review_list;            /* the new problems it brought (lint step 3, yc_review_list's lines), NULL none */
    bool want_focus;              /* its composer takes the keyboard next time it is built ("Continue") */
    int hist_at;                  /* Up in the composer: the draft is a message recalled, 1 + its place in the list then, 0 not */
    bool caret_end;               /* the composer's caret to the end next frame (text put there) */
    bool is_draft;                /* a draft (model_draft): the UI's, id 0, a thread once its first message is sent */
    char *opts_agent;             /* with no session's options: the agent whose options (RK_AGENTOPTS) its configs are, and their version */
    char *opts_path;              /* the key's path those came from ("agent \t model") */
    char *want_model;             /* a draft switched with a model of the other agent's (the model menu): picked once its options come */
    bool configs_live;            /* its configs are its session's (EV_CONFIG), not its agent's last ones */
    ui_command *cmds;             /* its agent's commands: its session's (EV_COMMANDS), else the agent's last ones (RK_AGENTOPTS "cmds:") */
    int ncmds;
    bool cmds_live;
    char *cmds_agent;             /* whose the cached ones are, and their version */
    uint64_t cmds_ver;
    char *bg;                     /* its agent's background tasks running (EV_SUMMARY's blob): "id \t kind \t what \t flags \t
                                   * output file \t limit \t since" lines (msg.h); NULL none */
    int nbg;
    char *bg_ended;               /* those just ended: "id \t kind \t what \t how \t since \t ended \t limit" lines (the "!"
                                   * dropped; shown for YC_BG_LINGER_MS from their end); NULL none */
    int nbg_ended;
    ui_subagent agents[YC_SUBAGENTS];   /* this turn's sub-agents (EV_SUMMARY's blob, its "@" lines) */
    int nagents, agents_running;
    bool tray_open;               /* the list over the composer (sub-agents, background tasks) is open */
    int64_t parent;               /* a sub-agent's conversation: its parent thread and the row there (parent_seq), 0 none */
    int parent_seq;
    int64_t sub_view;             /* the sub-agent conversation shown beside this one, 0 none */
    int64_t sub_was;              /* the last one shown there: drawn while the panel closes (by id: it may be gone) */
    int64_t sub_shown;            /* the one the panel drew last, and since when another took its place (cui_time): it fades in */
    double sub_since;
    bool sub_list_open;           /* the panel's list of its children (chat.c's sub_list) is open; closed it is one line */
    struct ui_queued { int id; char *text, *files; struct yc_card_view *cards; int ncards; } *queue;   /* messages for after the running
                                   * turn (EV_QUEUE); cards: a message from another thread (client/msgcard.h) */
    int nqueue;
    bool queue_held;              /* they wait for "go on" (the turn before was stopped or failed, or after a restart) */
    bool unresponsive;            /* it did not stop when asked (EV_STATUS i2): it can be stopped by force */
    bool pinned, archived;        /* the list's (EV_MARKS) */
    char *agent_next;             /* G20 (EV_AGENT_NEXT): the agent its next message goes to, chosen, NULL none */
    char *role;                   /* batch 8: the role it runs as (EV_THREAD's blob; a draft's: chosen), NULL the agent's own */
    int64_t home;                 /* the project whose list it is in: where it was started, not where it works (the core's: EV_THREAD); 0 no row of its own */
    int64_t driven;               /* J15: the thread that drives it ("take over"; J53: the person may talk to it too), 0 none */
    int64_t taken_from;           /* J53: taken over by the person from this thread ("give it back"), 0 none */
    int64_t work;                 /* plan 30: the item of a list it does or did, 0 none: the list shows it, not what its driver has under way besides */
    int sent_waiting, sent_running, sent_all;   /* J18, J19: the threads it drives (EV_SUMMARY's base) */
    bool note_seen;               /* notifications (view.c): looked at once, then what it was doing then */
    int seen_sent;                /* batch 14 D1: the last turn told the core the person saw (CMD_THREAD_SEEN) */
    int reviewed_sent;            /* the review turn told the core as accepted by being looked at (CMD_REVIEWED) */
    int note_status, note_ask;
    int wt_state;                 /* its worktree's YC_WT_* (EV_WORKTREE): being made, or could not be (wt_error why) */
    int64_t wt_id;                /* its row, 0 none (model_tree_own) */
    char *wt_error;
    bool wt_merging;              /* worktree step 5: an update to its base left conflicts in it */
    struct ui_tree *trees;        /* plan 25: the worktrees attached to it besides its own (ui/trees.h), first attached first */
    int ntrees;
    int64_t snooze_until;         /* out of the list until then (Unix s), 0 not */
    int reveal_seq, reveal_frames;   /* the conversation goes to this item (a sub-agent's card) for so many frames, 0 none */
    uint64_t opts_ver;
    bool draft_worktree;          /* a draft's: the thread it becomes gets a worktree */
    bool draft_agent_own;         /* P5b, a bot's draft: its agent picked (not the bot's, which it follows otherwise) */
    bool draft_keeps;             /* plan 30: the thread it becomes is the project's main conversation */
    bool draft_list;              /* ... it shows the project's list of work, which has no main conversation: a page, not to be written in */
    int draft_wt_base;            /* that worktree's start: YC_WT_BASE_* (worktree step 4) */
    char draft_wt_ref[128];       /* the branch it starts from (BASE_BRANCH) */
    bool draft_wt_carry;          /* the folder's uncommitted changes go with it */
    char *draft_wt_at;            /* else: in this worktree that is there already (its path), NULL none */
    int held_lo, held_hi;         /* the items that may have their content here (model_items_window) */
    int stale_page;               /* a page that did not fit the index, refreshed once at stale_ver: the same again, the
                                   * index is what is off and is asked for again (model.c use_page); -1 none */
    uint64_t stale_ver;
    bool can_revert;              /* the agent can rewind its conversation (after handoff_turn) */
    bool can_restart;             /* G28: it can go back in a new session (any agent; not a sub-agent's) */
    int handoff_turn;             /* the last handoff's turn: the turns up to it are not rewound natively; 0 none */
    int64_t origin;               /* G44: the thread whose agent started it (MCP start_thread), 0 the person */
    char *draft_buf;       /* S4: the composer's text, UI_DRAFT_CAP bytes when first used (ui_draft); NULL: empty */
    char **attach;                /* files attached to the draft, absolute paths */
    char **attach_tok;            /* each one's placeholder in the draft ("[Image 1]": a picture's), NULL none; one piece in the text */
    int nattach;
    int attach_next;              /* the last picture number given in this thread (not reused while it runs) */
    char *insert;                 /* placeholders to put in at the caret when its composer is next built, NULL none */
    ui_quote *quotes;             /* passages quoted from the conversation, shown as chips, sent before the text */
    int nquotes;
    double started;               /* when the current turn started, for the elapsed time */
    int64_t updated;              /* when it last worked (Unix seconds): the session view's "Recent" */
    bool at_bottom;               /* the chat was scrolled to the end last frame */
    float scroll_off, view_h, view_w;   /* how far the chat is scrolled (where it jumps to, this frame), its visible size */
    float pane_h;                 /* last frame: the conversation and all under it (composer, bars): what their sizes are a part of */
    bool jumped;                  /* this frame's scroll_off is a jump's: no anchor */
    float view_top;               /* last frame: the chat's top on screen (its scroll anchor is the first item below it) */
    unsigned chat_frame;          /* frames of its chat built */
    int built_lo, built_hi;       /* the items built in the last of them */
    double wait_since;            /* placeholders shown since (cui_time; their 150 ms delay and breathing), 0 none */
    bool shown_once;              /* its chat has drawn an item's content: nothing to hold the last thread's for */
    bool cached;                  /* batch 9: from a remote environment's display cache, not confirmed by its core yet */
} ui_thread;

typedef struct { int64_t id; char *name; } ui_member;   /* of a project group: the project, its name as last known */
#define UI_GROUP_OWN (-1)
typedef struct {
    int64_t id;
    int64_t root;                 /* its folder's root */
    char *name, *path;
    char *label;                  /* its Dock tile's name, the person's (EV_PROJECT s3, 12-10); NULL its initials */
    bool collapsed;               /* its group in the thread list closed */
    bool where_new;               /* the last draft's "where it runs": a new worktree (kept in the session), from where_base/ref */
    int where_base;
    char where_ref[128];
    int64_t bot;                  /* a bot's folder: the bot (EV_PROJECT's i2), 0 none */
    bool group;                   /* plan 26: a project group (EV_PROJECT's seq); its members (EV_GROUP), some maybe not on the list now */
    ui_member *members;
    int nmembers;
    int64_t view_member;          /* the one the views are on: a member, 0 the first there, UI_GROUP_OWN its own folder (kept with its root's state, session.c) */
    int64_t space;                /* batch 23: the space it is in (EV_PROJECT's ver), 0 none; read by ui_space_of (one not known: none) */
    int order;                    /* its place among the projects (EV_PROJECT's i3): M.projects is kept in it */
    int64_t last_shown;           /* 12-11, the workbench: the thread the window last showed in it, 0 its blank page (session.c
                                   * keeps it by its folder; ui_project_focus goes back to it when nothing in it needs the person) */
    bool last_known;              /* last_shown noted: false, never shown yet */
    /* EV_PROJECT_SUMMARY (batch 14 D1): what its threads are at, the core's count */
    int sum_running, sum_waiting, sum_review, sum_error;
    int sum_more;                 /* threads of those not in sum_list (past YC_DOCK_ASKS of their kind) */
    uint64_t sum_ver;             /* 0: none come yet */
    bool sum_marked;              /* one of its threads was marked unread (EV_SUMMARY): the next count's rise is no turn done (M.dones) */
    char *sum_list;               /* its threads stopped on an error, waiting, running, to review: "thread \t e|w|u|r \t time \t title" lines (msg.h EV_PROJECT_SUMMARY), NULL none */
    bool cached;                  /* batch 9: from a remote environment's display cache, not confirmed yet */
} ui_project;

typedef struct { int64_t id; char name[YCS_NAME_CAP]; } ui_space;   /* batch 23: a space (EV_SPACES), in their order */

typedef struct {                  /* a bot (EV_BOT), the core's record's copy */
    int64_t id, project;          /* project 0: its folder being made */
    char *name, *agent, *folder;
    char *role;                   /* batch 8 step 6: its role (persona = its background), NULL an older bot */
    bool paused;
    int mem_pending;              /* memory lines waiting for the owner (EV_BOT's i3 bits 8-15) */
    int waiting;                  /* the rest: requests, questions, automations stopped (bits 16-23) */
    int wait_asks;                /* ... of them its questions and proposals (EV_BOT's seq) */
    int64_t home_thread;          /* its main conversation (EV_BOT's thread), 0 none (docs/design/bot/page.md) */
    int64_t next_min;             /* its soonest automation (EV_BOT's i2, Unix minutes), 0 none */
    char *limits;                 /* J51: its home's unattended settings (EV_BOT's blob, JSON), NULL none */
} ui_bot;

enum { YC_WT_BASE_HEAD = 0, YC_WT_BASE_BRANCH, YC_WT_BASE_REMOTE };   /* a new worktree's start (the core's opts "base") */
typedef struct { char path[512], branch[128]; bool current; } ui_wt_entry;
int model_worktrees(int64_t root, ui_wt_entry *out, int cap, int prio);   /* RK_REPOS' worktrees (the folder's own first) */

/* RK_MARKS decoded (model.c): a file's lines changed since HEAD, for the gutter */
typedef struct { cui_line_mark *m; int n; } ui_marks;

/* RK_BRANCHES decoded (model.c): l local, r remote, t tag */
struct ui_branch { char kind; char *name; bool current; };
typedef struct { struct ui_branch *b; int n; } ui_branches;
typedef struct { yb_problem *p; int n; } ui_problems;   /* RK_PROBLEMS decoded (lint step 2) */

typedef struct {
    char *id, *name, *detail;
    bool available;
    char *brand;                  /* whose mark it shows: a profile its base's */
    char *base, *home;            /* a profile's (research/ycode-多账号与多供应商设计.html 2): what it is of, its config folder */
    bool no_instructions;         /* AC2: an account of Claude Code's that does not read ~/.claude/CLAUDE.md, though there is one */
    char *missing;                /* a variable it uses that the login shell lacks (it is not available), NULL none */
    bool user;                    /* from agents.json: removable */
    char *url, *wire, *models_url;   /* a provider's (research/ycode-多账号与多供应商设计.html 7): its API, how Codex speaks it */
    char *provider;               /* whose API (a preset's name), NULL: guessed from url (providerview.c) */
    char *quota;                  /* batch 13: agents.json's "quota" (JSON text), NULL: asked by its URL */
    bool quota_cred_set;          /* it has another credential for its quota (the value stays in the core) */
    char *cmd;                    /* its command (a custom agent's, to edit) */
    bool disabled, builtin, installed;   /* switched off; one of the core's own; its command found */
    char *args_text;              /* the arguments a person added (a built-in's after its own; a custom one's), one line */
    struct { char *name, *value; bool kept; } *env;   /* its variables; kept: a secret, the value a hint (sent back it stays as it is) */
    int nenv;
    char *driver;                 /* "claude", "codex", "acp" */
    char *cli;                    /* which CLI it is, for its accounts ("claude", "codex", "agy", "grok"), NULL: it has none here */
    char *login_cmd;              /* an account's: the line that logs it in in a terminal */
    char *key_hint;               /* its key as shown: "••••abcd", or the ${NAME} it is taken from; never the key */
    char *models;                 /* its models, JSON [{value, name}], NULL the agent's own */
    int nmodels;
    char *api;                    /* api-client.md AP3: an endpoint asked directly only ("chat" / "messages"): one of M.direct */
    bool allow_lan;               /* http to a private network allowed */
    int direct;                   /* it can be asked directly: YC_DIRECT_* + 1 (0: it cannot); what "test direct" found */
    char *direct_why;             /* the server's words when it refused (or a message id) */
} ui_agent;

/* a subscription agent's login as the core has it (EV_AGENT_AUTH; core/agent/login.c) */
#define UI_AUTHS 24   /* agents whose login state is kept; past it, the oldest goes */
typedef struct {
    char *agent;
    int state;                    /* YC_AUTH_* */
    char *email, *plan, *method, *expires, *url, *user_code, *error;
    bool needs_code, codex;
    bool no_logout;               /* it cannot be logged out from here */
    double asked;                 /* when the window last asked for its state (cui time), 0 never */
} ui_auth;

/* a provider's models as its API listed them (EV_PROVIDER_MODELS), for the settings window's provider dialog */
typedef struct {
    int64_t seq;                  /* the request answered; the dialog's last */
    bool ok;
    char *json, *error;           /* [{value, name}], or why there is none */
} ui_provider_models;

/* a changed file (RK_CHANGES); its texts are another resource, fetched for the file shown (model_diff_text) */
typedef struct {
    const char *path;             /* into the list's data */
    char status;
    int added, removed;
    bool staged;                  /* the staging area differs from HEAD (a hunk staged) */
} ui_diff_file;

/* a changed file's texts (RK_DIFFFILE), pointing into the resource's data */
typedef struct {
    const char *old_text, *new_text;   /* NULL: that side has no such file; "(binary file)" */
    const char *index_text;            /* the staging area's text when it is not old_text's, else NULL */
    cui_syntax_span *spans[2];         /* syntax colors of the old and new text (syncolor.c), or NULL */
    int nspans[2];
} ui_diff_text;

/* the folder's git letters (RK_GITSTATUS), sorted by path; folders get their contents' most prominent */
typedef struct { struct ui_git_mark { const char *path; char letter; } *m; int n; char *mem; } ui_gitstatus;
/* while a thread's agent works: the paths it changed this turn (RK_AGENTCHG), sorted */
typedef struct { const char **p; int n, nfiles; } ui_paths;   /* nfiles: the file index's files, its folders ("a/") after them */

enum { UI_LINK_NONE, UI_LINK_OK, UI_LINK_BROKEN };   /* ui_dir's links */
typedef struct {
    char *path;                   /* folder, relative; "" is the root */
    char **names;
    bool *dirs;
    bool *ignored;                /* git ignores it: the tree greys it */
    unsigned char *links;         /* UI_LINK_*: a symbolic link (listed as what it points at), the tree marks it */
    int n;
    int more;                     /* entries past the core's limit, not listed (B6), 0 none */
} ui_dir;

typedef struct {
    int64_t root;                 /* whose folder the panel shows */
    char **open;                  /* expanded folders */
    int nopen;
    char *path;                   /* the previewed file (its content: model_file) */
    int goto_line;                /* the editor: scroll to this line (1 based) next frame; 0 none */
    int goto_at, goto_len;        /* with goto_line: select these bytes of the line (the editor) */
    char *folder_pick;            /* the folder of the tree row clicked last: where a new file goes */
    bool tree_focused;            /* the tree was clicked last: its selection in the focused color */
    char *reveal_path;            /* once this file has loaded: goto_line etc. from the reveal_* below */
    int reveal_line, reveal_at, reveal_len;
    bool markdown_source;         /* .md shown as source instead of rendered */
} ui_files;

/* a file as on disk (RK_FILE): what its copy decodes to. Its text (FILE_TEXT) or path (FILE_IMAGE) is
 * the copy's blob itself, n bytes, until the editor takes it */
typedef struct { int kind; long long size; size_t n; } ui_file;

typedef struct {
    uint64_t ver;                 /* the version held; 0 none yet: a new one is a change on disk */
    int kind;                     /* FILE_* */
    long long size;
    const char *body;             /* FILE_TEXT's text, FILE_IMAGE's path; NULL when taken or none */
    size_t n;
    bool loading, taken;
    double since;                 /* loading: since when (cui_time), 0 not asked yet (it is this frame) */
    const char *error;            /* it could not be read (it may be gone) */
} ui_file_state;

/* a search's hits (RK_SEARCH) as they come, grouped by file in order; they point into the copy's data */
typedef struct {
    const char *path, *text;
    int line;                     /* from 1 */
    int col, len;                 /* the match in text, bytes; len 0: an empty match */
    int at;                       /* the match's byte in the whole line */
    uint32_t path_at, text_at;    /* where path and text are in the copy's data (it moves as batches come) */
} ui_search_hit;

typedef struct {
    ui_search_hit *hits;
    int nhits, cap;
    int files;                    /* distinct paths among the hits */
    bool done;                    /* the last batch is in */
    uint32_t error_at;            /* git could not list the files ("\terror\t<why>"): where why is in the data, 0 none (A4) */
} ui_search;

/* a search of a folder's files: the key's (RK_SEARCH) */
typedef struct {
    int64_t root;
    int flags;                    /* YC_SEARCH_* */
    char *spec;                   /* yb_search_spec's; NULL: no search */
} ui_search_key;

enum { PANEL_CHANGES = 0, PANEL_FILES };

enum { TAB_THREAD = 0, TAB_FILE, TAB_DIFF, TAB_DRAFT };   /* TAB_DRAFT: a project's draft (A), by its root */
enum { TAB_PSEUDO_TERM = 100 };   /* drawn like a tab, not one of M.tabs (tabs.c ui_tabs_pseudo) */
enum { FILE_MODE_SOURCE = 0, FILE_MODE_SPLIT, FILE_MODE_PREVIEW };
#define UI_MAX_TABS 64   /* tabs open at once; past it a new one is not opened, a restored session keeps the first */
typedef struct {
    int kind;                     /* TAB_* */
    int64_t thread;               /* TAB_THREAD: the thread; TAB_DIFF: the thread whose turn it shows, 0 the root's working tree */
    int64_t root;                 /* the folder it is of (TAB_FILE's only key; set for every tab) */
    char *path;                   /* TAB_FILE: relative to the root's folder */
    bool preview;                 /* opened with one click: the next preview replaces it */
    int mode;                     /* a file that previews: FILE_MODE_* */
    int pane;                     /* the leaf of the pane tree it is in (panes.c) */
    bool shown;                   /* the one its pane shows */
    double opened;                /* when it was added (yb_now): it grows in (tabs.c); 0 restored, no motion */
    uint32_t uid;                 /* its own number, never given again (ui_tab_uid): its canvas's id, which an index would
                                   * hand to the next tab the frame after one before it closes */
} ui_tab;

#define UI_BOT_NOTES 8
typedef struct {
    ui_project *projects;
    int nprojects;
    unsigned dones;               /* times a project's count of threads to review went up (its first summary not one): the Dock's handle */
    ui_thread **threads;          /* newest first */
    int nthreads;
    ui_thread **subs;             /* sub-agents' own conversations (EV_THREAD with a parent): not threads of the list */
    int nsubs;
    ui_agent *agents;
    int nagents;
    ui_agent *direct;             /* api-client.md AP3: endpoints asked directly only (RK_AGENTS' "api" driver): never agents */
    int ndirect;
    ui_bot *bots;
    int nbots;
    ui_provider_models provider_models;
    ui_auth auths[UI_AUTHS];
    int64_t selected;             /* thread id, 0 none */
    int64_t current_project;      /* the project picked last, for when no thread is selected */
    int64_t select_next_new;      /* select the next new thread of this project */
    /* diff panel */
    bool diff_open;               /* the right panel is open */
    int panel;                    /* PANEL_CHANGES or PANEL_FILES */
    ui_files files;
    bool term_open;
    float term_height;
    int64_t diff_project;
    int64_t diff_thread;          /* whose turn's changes these are; 0: the root's working tree */
    int64_t diff_root;            /* the folder they are of */
    int diff_turn;                /* 0: working tree, n: the changes of turn n, YC_TURN_TREE: all of the attached worktree diff_tree's */
    int64_t diff_tree;
    int64_t diff_folder;          /* with a turn: another folder it changed files in (a row of RK_TURNFOLDERS), 0 its conversation's own (views/turnsview.c) */
    bool diff_first;              /* a turn was asked for, not a folder of it: the first it changed something in */
    const ui_diff_file *diff_files;   /* RK_CHANGES of (diff_thread, diff_turn): its copy's (model_changes_point) */
    int ndiff;
    unsigned diff_gen;                /* one more each time diff_files is another list (its address may be the freed one's) */
    int diff_selected;
    char *diff_keep;              /* the selected file's path: selected again when the list changes */
    bool diff_loading;            /* nothing to show yet */
    const char *diff_error;       /* the copy's reason (not a repository), or NULL */
    bool quit_all;                /* "Quit completely": the window goes and the core with it (main.c) */
    bool core_bye;                /* EV_BYE: the core ends for a complete quit another client asked for; this window goes too */
    bool raise;                   /* EV_RAISE: a second launch asked for this window (main.c brings it to the front) */
    char *raise_args;             /* what that launch was started with (--open-thread=N, --open-settings), NULL none */
    bool front;                   /* the window to the front, no more (a notification clicked: ui_go_to_thread; main.c) */
    int link_state;               /* the link to the core (proto/link.h YC_LINK_*), from EV_LINK; 0 in process too until told */
    double link_back_at;          /* when it last came back (yb_now) */
    bool git_busy;
    bool git_net;                 /* the busy one is a push, pull or fetch: it can be cancelled (CMD_GIT_CANCEL, C5) */
    bool git_writing;             /* a commit message being written by an agent (CMD_GIT_MESSAGE) */
    char *git_fail;               /* the last commit's failure (git's words), for "Ask the agent to fix it"; NULL none */
    int64_t git_fail_root;
    char commit_msg[2048];
    bool commit_amend;            /* the Git view's "Amend the last commit" */
    char **commit_skip;           /* files left out of the commit (their box unticked) */
    int ncommit_skip;
    /* tabs (tabs.c) */
    ui_tab *tabs;
    int ntabs, active_tab;        /* -1: none */
    /* the sidebar */
    bool outline_open;            /* the outline under the files tree */
    int sidebar_view;             /* VIEW_* */
    bool threads_open;            /* the threads panel at the sidebar's foot (A) */
    bool bots_panel_closed;          /* A: the bots' panel above the threads' folded (docs/design/bot/page.md) */
    bool groups_panel_closed;        /* ...the project groups' under it (plan 27) */
    int64_t draft_project;        /* the draft shown with no thread selected (C's page, A's draft tab), 0 none */
    /* C (PREF_LAYOUT thread page): the panel beside the page, its state the root's (session.c) */
    bool panel_open, panel_view;  /* open; showing the sidebar's view (M.sidebar_view) rather than its tabs */
    bool panel_term;              /* showing the root's terminals (before a view or a tab) */
    bool panel_term_tab;          /* the terminals' tab is in the panel's strip (closed: hidden, the shells go on) */
    bool panel_max;               /* the panel takes the page's place */
    bool panel_front;             /* the panel, not the page, is where the person is (the last press, a file or a diff opened):
                                   * the status bar tells of its file; else of the page's thread */
    float page_width;             /* the page's width beside the open panel as dragged, 0 the default */
    float drawer_width;           /* the panel's drawer (a sidebar view) as dragged, 0 the default */
    float threads_height;         /* its list's height as dragged, 0 the default */
    float bench_threads_height;   /* the workbench's threads over its files, as dragged by the edge between, 0 the default */
    float bots_height;            /* the Bots' list as dragged (every layout's), 0 as high as its rows */
    float groups_height;          /* the project groups' list, the same way */
    float lead_width, bot_width;  /* the panel beside the conversation as dragged (views/sidepage.c): a list of work's page, a bot's; 0 the default */
    float sub_width;              /* a sub-agent's conversation beside its thread's, 0 a share of the room */
    float preview_share;          /* a file's preview beside its source: its part of the two, 0 a half */
    float outline_height;         /* the outline's rows under the files, as dragged, 0 ten rows */
    float activity_height;        /* C: the activity's list as dragged: it is as high as its rows, up to this; 0 a share of the sidebar */
    bool sidebar_shown;
    float sidebar_width;          /* 0: the default */
    /* batch 9: the environments this computer knows (EV_ENVS, from its own core), and the current one (ui/env.c) */
    struct ui_env { char id[24], name[128], route[512], machine[40], last_route[16], direct[512], server[128]; int64_t last_at; } envs[YC_ENVS];   /* server: a "srv:<id>" route's name, "" gone */
    int nenvs;
    char env[24];                 /* the current environment's id, "" this computer */
    struct ui_platform { char id[17], name[128]; char *config; } platforms[YC_PLATFORMS];   /* (EV_ENVS s2) */
    int nplatforms;
    char home_machine[40];
    bool applying_cache;          /* (model.c: the events applied now come from the display cache) */
    bool env_cached;              /* the remote environment shown is its display cache until its core greets the window */        /* this computer's core's machine id (its EV_HELLO) */
    char *remote_key;             /* EV_REMOTE_KEY: the direct key, copied by the settings page and forgotten */
    char *remote_share, *remote_share_error;   /* EV_REMOTE_KEY i1 1: a share code's pairing link, or why not */
    char *remote_link_code;                    /* EV_REMOTE_KEY i1 2: the browser login's code while it waits (i1 3: over) */
    char *platfetch_config, *platfetch_info, *platfetch_error;   /* EV_REMOTE_KEY i1 4: a platform found by its address (views/platfield.c) */
    unsigned platfetch_seq;                                      /* each answer */
    int remote_link_over;                      /* i1 3 seen: 1 joined, 2 not (the selftest's) */
    int askpass_seq;              /* ssh's question waiting for the person (EV_ASKPASS), 0 none */
    char *askpass_text;
    /* batch 9: the core this window's current link reaches (EV_HELLO's s1) */
    struct {
        bool remote;              /* it came by a bridge: a core on another machine */
        bool notify_here;         /* EV_NOTIFIER: this window posts the system notifications (always, for a local core) */
        int scope;                /* YC_SCOPE_* this window was let in with (LOCAL for a local core) */
        char machine[40], os[12], sep[4];
        char *home;               /* the core's home folder (paths shown with "~" by it, not by this machine's) */
        double clock_skew;        /* the core's clock less this one's, seconds (R7: "3 minutes ago" by the core's time) */
    } core;
    /* batch 23, spaces (ui/spaces.h): known once the core sent them (an older core never does: nothing of them shows) */
    ui_space spaces[YC_SPACES_MAX];
    int nspaces;
    bool spaces_known;
    /* toasts to show this frame */
    char *toast_text;
    int toast_tone;
    /* what bots have their owner know (EV_BOT_NOTE), taken by view.c each frame; past UI_BOT_NOTES the oldest goes */
    struct { int64_t bot, thread; char title[256], body[512]; int tone; bool asks; } bot_notes[UI_BOT_NOTES];
    int nbot_notes;
} ui_model;

extern ui_model M;

void model_apply(yc_msg *m);
void model_forget_all(void);   /* batch 9: another environment current: every project, thread and bot of the old one gone */
unsigned long model_seen(int kind);   /* events of this kind applied so far (self tests) */              /* consumes nothing; the caller frees */
void model_res_kinds(void);               /* what the read model does with resources' data (ui/res.h), once at start */
/* a file's changed lines (RK_MARKS), used this frame at prio: never NULL, empty until they come */
const ui_marks *model_marks(int64_t root, const char *path, int prio);
/* who changed each line of a file last, as on disk (RK_BLAME): its commits, a commit index a line (-1 none) */
typedef struct { const char *oid, *author, *summary; int64_t time; bool uncommitted; } ui_blame_commit;
typedef struct { ui_blame_commit *c; int nc; int32_t *line; int nlines; } ui_blame;
const ui_blame *model_blame(int64_t root, const char *path, int prio);   /* NULL until in */
/* The chat shows items lo..hi of t this frame: their pages are used (fetched, filled in), and the content
 * of items far from them goes (their entries and heights stay). */
void model_items_window(ui_thread *t, int lo, int hi, int prio);
/* an open tool card's output whole: the item's own when it is not cut, else RK_TOOLOUT's (NULL until it is in) */
const char *model_tool_output(ui_thread *t, const ui_item *it, size_t *n);
/* a folder's working tree's changes, used this frame, whatever the Git view is on: NULL not in yet. They point into the copy's data:
 * until its next version (ver) */
const ui_diff_file *model_root_changes(int64_t root, int prio, int *n, uint64_t *ver);
/* the views' git resources, used this frame at prio; never NULL */
const ui_gitstatus *model_git_status(int64_t root, int prio);
char model_git_letter(const ui_gitstatus *gs, const char *path);
const ui_paths *model_agent_changes(const ui_thread *t, int prio);
bool model_agent_changed(const ui_paths *ac, const char *path);
/* the change list of (M.diff_thread, M.diff_turn), used this frame: M.diff_files and the rest point at it */
void model_changes_use(int prio);
void model_changes_point(void);   /* M.diff_* from the copy held, after diff_thread or diff_turn changed */
const ui_diff_text *model_diff_text(const ui_diff_file *f, int prio);   /* NULL until it is in */
void model_changes_of(int64_t *id, int *n);   /* whose changes the diff shows: RK_CHANGES' id and n */
#define UI_DRAFT_CAP 16384
char *ui_draft(ui_thread *t);             /* S4: the thread's composer text, allocated (UI_DRAFT_CAP) when first asked for */
bool ui_draft_has(const ui_thread *t);    /* it has text (nothing allocated to tell) */
const char *ui_draft_text(const ui_thread *t);   /* to read: "" when none was allocated */
ui_thread *model_thread(int64_t id);      /* below 0: the project's browsing thread (msg.h) */
ui_thread *model_sub_thread(int64_t parent, int seq);
void model_commands(ui_thread *t, const char *json);   /* EV_COMMANDS' list (or the agent's kept one) into t */
const ui_command *model_command(const ui_thread *t, const char *name, size_t n);   /* the one of that name, NULL none */   /* the sub-agent conversation under that row, NULL none */
ui_project *model_current_project(void);
ui_project *ui_list_project(void);       /* the project whose list has the conversation shown: the current one, or the one that sent it there */
ui_project *model_project(int64_t id);
int64_t model_view_root(void);                 /* the file, search and Git views' folder: model_current_root's; with a project group in front, the member chosen (groups.c) */
int64_t model_current_root(void);              /* the folder the window is on: the selected thread's, else the current project's */
const char *model_root_path(int64_t root);      /* its folder (a worktree, or a project's); NULL unknown */
int64_t model_root_by_path(const char *path);   /* 0: no project or thread is on it */
ui_project *model_root_project(int64_t root);
bool model_root_in_use(int64_t root);          /* a project's folder or a thread's (its terminals are kept for it) */
const char *model_root_branch(int64_t root);
/* a project's draft (research/ycode-root与会话草稿设计.html 2): a thread of the UI's own (id 0) whose
 * composer is written in until its first message makes it a real one; make: one when it has none */
#define UI_DRAFTS 64   /* drafts kept; past them a new project's is not made */
ui_thread *model_draft(int64_t project, bool make);
void model_draft_configs(ui_thread *d, const char *json);   /* its agent's options as the configs; choices made kept */
char *model_draft_choices(const ui_thread *d);              /* {id: value} of its configs (CMD_NEW_THREAD s4), NULL none */
void model_draft_drop(int64_t project);
bool model_draft_written(int64_t project);    /* it has text or files in it (kept, listed, saved) */   /* the branch checked out there (a thread's on it, or its branch list's), NULL unknown */
const ui_agent *model_agent(const char *id);
const char *model_agent_brand(const char *id);
ui_auth *model_auth(const char *agent, bool make);   /* its login state, made empty when make */   /* the mark an agent (or model name) shows: a profile's base's */
void model_files_reset(int64_t root);            /* the files panel now shows this root's folder */
/* a file of the thread's folder as on disk, used this frame (prio); the editor takes its text, and asks
 * for it again when it needs it after that */
ui_file_state model_file(int64_t root, const char *path, int prio);
char *model_file_take(int64_t root, const char *path, size_t *n);
void model_file_refetch(int64_t root, const char *path);
void model_files_collapse(void);                 /* closes every folder of the files view */
/* Syntax colors of chat code blocks (syncolor.c), kept by a hash of the
 * fence's language and code. model_code_spans: true when the block is known
 * (*spans NULL when the language has no colors). model_code_store keeps
 * colors for a block; model_code_asked makes room for one (false when the
 * cache is full of blocks in view). */
bool model_code_spans(uint64_t key, const cui_syntax_span **spans, int *count);
void model_code_store(uint64_t key, cui_syntax_span *spans, int n);
bool model_code_asked(uint64_t key);
int model_code_colored(void);                    /* code blocks with colors (for the self test) */
void model_frame(void);                          /* once per frame, before the UI is built (ages the code colors) */

/* A search's hits so far, used this frame (never NULL); *running while more may come. A key set to
 * another lets go of the old one at once (its search stops) */
const ui_search *model_search(const ui_search_key *k, int prio, bool *running, const char **error);
void model_search_set(ui_search_key *k, int64_t root, int flags, const char *include, const char *exclude, const char *nav, const char *query);
void model_search_again(const ui_search_key *k);   /* the same search over the files as they are now */
/* every file of the thread's folder (RK_FILEINDEX), used this frame; NULL until it is in */
const ui_paths *model_file_index(int64_t root, int prio, uint64_t *ver);

#endif
