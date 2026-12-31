/* Messages between the UI thread and the core thread.
 *
 * Both directions use the same plain struct: a kind plus a few ids, ints and
 * owned strings, and a blob. The UI never touches core state and the core never
 * calls CUI; everything crosses through these two queues. A message must survive
 * being written out and read back (proto/wire.h): no pointers, binary data with
 * its length (CLAUDE.md R2).
 *
 * Data the UI shows comes as resources (research/ycode-异步资源设计.html 4-7): the
 * UI subscribes to a key (CMD_SUB) while it uses it, the core answers with
 * EV_RES and keeps the subscriber up to date; commands that change things stay
 * plain CMD_*. */
#ifndef YC_MSG_H
#define YC_MSG_H

#define YC_TILE_LABEL 10  /* a project tile's own name: characters at most (CMD_PROJECT_ICON "=text"); longer is refused */

#include "base/util.h"   /* (YB_T, yb_t: what YC_T and yc_t are) */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* core -> UI */
enum {
    EV_NONE = 0,
    EV_PROJECT,        /* project, s1 name, s2 path, i1 its folder's root (the key of its resources), i3 its place among the projects (CMD_PROJECT_MOVE),
                        * s3 its tile's name (CMD_PROJECT_ICON "=text"), NULL its initials; ver its space (EV_SPACES, batch 23), 0 none;
                        * seq 1 a project group (plan 26, EV_GROUP), 0 a project */
    EV_PROJECT_GONE,   /* project */
    EV_THREAD,         /* thread, project, s1 title, s2 agent id, i1 status, s3 branch, s4 worktree path, i2 last saved (Unix seconds as a uint32: to 2106),
                          i3 its folder's root: threads on one folder share its resources; ver its parent thread, seq the parent's
                          row (a sub-agent's own conversation, research/ycode-对话页优化设计.html 8), 0 none: not a thread of the list; base the thread that started it (G44, MCP), 0 the person;
                          blob "role \x1f driver \x1f back \x1f item \x1f home" (what is after the last that is there left out): the role it runs as, the thread that
                          drives it (J15), the one it can be given back to when the person took it over (J53), the item of a list it does or did (plan 30), the project whose
                          list it is in when that is not its own (2026-12-30: where it was started; 0: no row of its own, whoever sent it out says it) */
    EV_THREAD_GONE,    /* thread */
    EV_STATUS,         /* thread, i1 status, s1 error text or NULL, i2 1: it did not stop when asked (YC_STOP_GRACE): it can be
                          stopped by force (CMD_FORCE_STOP) */
    EV_SUMMARY,        /* thread, i1 permission requests waiting, i2 its items, i3 its turns, ver when the current turn started
                          (Unix ms, 0 none): what the sidebar and the window show without the items (R7: the core's clock);
                          the oldest request waiting, to answer it from the thread list (CMD_PERMISSION): seq its item, s1 its
                          title, s2 its options (the item's s3), s3 the start of its detail (YC_ASK_DETAIL bytes at most);
                          s4 the turn waiting for review (proto/items.h yc_review's text), NULL none; blob the agent's background
                          tasks still running (a shell started in the background, a sub-agent), a line each "id \t kind \t what \t flags \t
                          output file \t limit \t since" (limit: the ms the agent gives it before it kills it, 0 none known;
                          since: Unix ms the core first saw it in the agent's list, 0 not known), at most YC_BG_TASKS of them;
                          one the core keeps for the agent (start_task) has an id "yc:<number>", kind "shell" or "look" (run again until it is over);
                          then those that ended in the last YC_BG_LINGER_MS, a line each "!id \t kind \t what \t how \t since \t
                          ended \t limit" (how YC_BG_END_*, the times Unix ms), at most YC_BG_ENDED; then the sub-agents of the current turn (their rows), a line each
                          "@seq \t status \t started \t ended \t steps \t tokens \t what \t step" (Unix ms, ended 0 running; tokens 0
                          not known; what the row's title, step its last), at most YC_SUBAGENTS; one more field when it is an errand (plan 26: sent
                          to look something up, no row of its own: seq 0): its thread; NULL none. base: the threads it
                          drives, waiting (bits 0-15), running (16-31), all (32-47); bit YC_SUMMARY_UNSEEN (12-11) its last turn's
                          end not looked at yet (CMD_THREAD_SEEN): with it idle, a thread to review, or stopped on an error not seen; bit
                          YC_SUMMARY_AUTO (batch 15) YCode answers its requests, from YC_SUMMARY_AUTO_SHIFT how many it did; bit YC_SUMMARY_LISTED
                          (plan 30) it does an item of a list of work, not taken over by the person: what comes of its turn the list says (EV_LEAD) */
    EV_ITEM,           /* thread, seq, i1 kind, i2 tool status, s1 text, s2 title, s3 input, s4 output, i3 resolved; ver the items' version
                          (the item's own from now on); base the output's whole length when s4 is cut (proto/items.h yc_out_cut), else 0.
                          RK_ITEMS: sent only while the UI subscribes to the thread's items */
    EV_APPEND,         /* thread, seq, s1 text to append to the item's text; ver the items' version */
    EV_CONFIG,         /* thread, s1 JSON array of ACP configOptions */
    EV_USAGE,          /* thread, i1 used tokens, i2 context size, s1 cost text */
    EV_TOAST,          /* s1 text, i1 tone (0 info, 1 success, 2 danger) */
    EV_COMMANDS,       /* thread, s1 the agent's commands, JSON [{name, description, hint, group}] (ya_cmd_add): group "builtin",
                          "project", "user", "plugin", "skill" or "other"; the same kept for its agent (RK_AGENTOPTS "cmds:<agent>") */
    EV_CHECKPOINTS,    /* thread, i1 turns with checkpoints, i2 YC_REVERT_* (how it can go back), i3 the last handoff's turn (0 none) */
    EV_TRUNCATE,       /* thread, seq: items from seq on are gone (after a revert); ver the items' version */
    EV_GIT_DONE,       /* project, thread the root it was done in, i1 ok, i2 the CMD_GIT_* it answers, s1 message */
    EV_TERM_DATA,      /* thread: the root (EV_PROJECT i1, EV_THREAD i3) whose shell it is, not a thread; i3 the terminal (0..YC_TERMS-1), seq its shell's generation (CMD_TERM_OPEN's), s1 bytes (i1 of them),
                          ver the offset of the first of them in the shell's output (CMD_TERM_ACK answers with offsets) */
    EV_TERM_EXIT,      /* thread the root, i3 the terminal, seq its generation, i1 exit status; s1 why it never ran (a YC_T text: its
                        * worktree not made, the OS's words), NULL: it ran and ended; ver a server's: YC_SSH_* why; i2 1: closed (a client's CMD_TERM_CLOSE, or its
                        * folder gone), not ended by itself: every window's tab of it goes */
    EV_FILE_SAVED,     /* thread the root, s1 path, i1 1 saved, s2 error text when not */
    EV_UI_STATE,       /* s1 the JSON the UI saved last time (CMD_UI_STATE_SAVE), after the projects and threads; not sent when there is none.
                          s2 an environment's id: CMD_UI_STATE_GET's answer (s1 NULL: none kept) */
    EV_FILE_OP,        /* thread the root, i1 FILE_OP_*, i2 1 done, s1 the path (the new one for a rename, a move, a copy), s2 the error
                          when not, s3 a move's old path. FILE_OP_PICTURE: seq as asked, s1 the picture's, s3 the Markdown file's */
    EV_REPLACED,       /* thread the root, i1 matches replaced, i2 files written, s1 an error, or NULL */
    EV_RUN_CONFIGS,    /* thread the root: CMD_RUN_CONFIGS's edit is done, .ycode/run.json is there to open (the list is RK_RUNCONFIGS) */
    EV_FORMATTED,      /* thread the root, seq the CMD_FORMAT's, s1 path, s2 the formatted text (NULL when it failed), s3 why not */
    EV_RES,            /* a resource: the key (i1 RK_*, thread its id, i2 its n, s1 its path), i3 RES_*, ver its version, base the
                          version a RES_DELTA applies to, blob its data (RES_ERROR: the reason); seq 1 on a RES_ERROR: tried again;
                          seq 2 on a RES_SNAP: the core's kept result, maybe old, being computed again (V6: shown as refreshing) */
    EV_HELLO,          /* i1 YC_PROTO_VERSION, ver the core's epoch (its versions start again with a new one), i2 the client id,
                          i3 the seconds the core ran with no client before this one came (0 none: a window that comes to a core
                          that kept working without one says so, once); base the core's clock (Unix ms: the client keeps the
                          difference, R7); seq the capability bits chosen (YC_CAP_*); s1 JSON {machine (the core's machine id), name (what
                          devices call it: the setting remote.name, else its host name; yc_computer_name),
                          os ("macos", "linux", "windows"), sep ("/" or "\\"), home, build (yc_build_number), remote (this
                          client came by a bridge), scope (YC_SCOPE_*), route}. i1 0 with s1 {incompatible, min, max}: the
                          protocols do not meet, the connection ends (a remote link does not try again) */
    EV_SETTINGS,       /* s1 the settings as a JSON object ({"editor.stickyScroll": false, ...}: only those changed from their
                          defaults), seq the last CMD_SETTINGS_SET of the client it answers it took in (0 at start); before EV_HELLO
                          at start, and again after every change, to every client */
    EV_ATTACHED,       /* CMD_ATTACH_IMAGE's answer: thread, project and seq as it asked, s1 the picture's path in the data folder,
                          or NULL and s2 why not (core/fs/attach.c) */
    EV_MARKS,          /* thread, i1 pinned, i2 archived, ver snoozed until (Unix s, 0 not): how the list shows it (kept in its row) */
    EV_QUEUE,          /* thread, s1 its queued messages, JSON [{id, text, files, cards}] (files as CMD_PROMPT's s2; cards: a JSON array when it comes
                          from another thread, client/msgcard.h), i1 1: held (the
                          turn before was stopped or failed, or the app restarted): they wait for CMD_QUEUE resume */
    EV_LINK,           /* made by the client's own link (ui/link_socket.c), never sent by a core: i1 YC_LINK_* (proto/link.h),
                          i2 1: back after it was down (subscribe again, reattach the terminals) */
    EV_PONG,           /* CMD_PING's answer, to the client that asked; base the core's clock (Unix ms) */
    EV_PROVIDER_MODELS, /* CMD_PROVIDER_MODELS' answer, to the client that asked: seq its, i1 1 listed (s2 JSON [{value, name}]),
                          0 not (s1 why) */
    EV_AGENT_AUTH,     /* a subscription agent's login (core/agent/login.c), to every client: s1 the agent, i1 YC_AUTH_*, s2 JSON
                          {email, plan, method, expires, url (a login's page), user_code, needs_code, error, codex} */
    EV_WORKTREE,       /* thread, i1 its worktree's YC_WT_* (below), s1 why it failed (git's own words), NULL none: a thread whose
                          worktree is made when it is (docs/design/worktree/model-create.md), its first message waiting meanwhile.
                          ver its row (RK_CHANGES' id with YC_TURN_TREE: all it changed since it began), 0 none */
    EV_AGENT_NEXT,     /* thread, s1 the agent that takes it over with the next message (G20: chosen, not done yet; NULL none),
                          s2 its model (NULL: its default) */
    EV_BOT,            /* a bot (core/bot/bot.c, docs/design/bot/bot.md), to every client: ver its id, project its folder's project
                          (0 while the folder is made), s1 its name, s2 its agent, s3 its folder, i1 1 paused, i2 its soonest
                          automation's time (Unix minutes; 0 none, or paused), i3 bits: 1 a run of it going, 2 an automation of it on, 4 shown as a bot
                          (bots.enabled on: 12-10), 8-15 memory lines waiting for the owner, 16-23 the rest waiting for them, seq the same apart (bits: 0-7
                          requests of its conversations and what they sent out, 8-15 questions and proposals, 16-23 automations stopped by failures); thread its main
                          conversation (0 none; docs/design/bot/page.md), s4 the bot (role) whose home it is */
    EV_BOT_GONE,       /* ver the bot's id: deleted (its project goes by EV_PROJECT_GONE) */
    EV_SKILL_STAGED,   /* batch 8 J31: s1 the staged folder, s2 its name, s3 its SKILL.md (8 KB), s4 where it goes, i1 1 the
                          project's; blob its files "path \t 1 a script" a line each: to confirm (CMD_SKILL INSTALL / DISCARD). i2 1: an
                          update (s1 its name, s3 its diff, blob the files it changes): to confirm (UPDATE_APPLY) */
    EV_RAISE,          /* batch 11: a second launch of the app asked (CMD_RAISE) for the window to come to the front, to the windows but
                          the one that asked: s1 what it was started with ("--open-thread=N", "--open-list=N", "--open-settings"; NULL nothing) */
    EV_BYE,            /* batch 11: the core ends for a complete quit a client asked for (CMD_QUIT): every client goes too, and
                          does not start another core (to every client) */
    EV_CLIENTS,        /* batch 11, the windows as the tray shows them (core/clients.c): i1 windows connected, i2 1 one went without
                          saying goodbye (CMD_BYE) while the core was working (cleared when a window comes), i3 1 one does not
                          answer (its pings late, or its window not taking what it is sent), ver that one's process id, seq the
                          work going when one went (threads running, waiting, terminals busy) */
    EV_QUOTA_TEST,     /* batch 13 step 5: CMD_QUOTA_TEST's answer, to the client that asked: seq its, i1 1 an answer (s1 its quota
                          JSON, RK_QUOTA's shape), 0 not (s1 why: a kind as RK_QUOTA's error, s2 the provider's own words) */
    EV_PROJECT_SUMMARY,   /* batch 14 D1 (docs/design/product/project-dock.md): project, what its threads are at, counted by the core:
                          i1 running (a turn, a background task), i2 permission requests and questions waiting, i3 threads to
                          review (12-11: a turn ended that the person has not looked at, with or without changes; not running, not
                          stopped on an error, not waiting), seq threads stopped on an error (a sub-agent's and a driven thread's not
                          counted; batch 23: but one a driven thread waits for is: i2 has its requests' thread, its driver is
                          listed as waiting), base how many of those threads the list leaves out; ver up by one each time one of them changes; blob the threads stopped on an error, then waiting
                          (oldest first), then (12-16) running (the latest started first), then to review (the latest first),
                          YC_DOCK_ASKS of each at most, a line each "thread \t e|w|u|r \t time \t title" (time: Unix seconds, a
                          running one's turn's start, else when it was last updated; the title cut at YC_DOCK_TITLE bytes); sent
                          when they change (once a turn of the core's loop at most), and for each
                          project at start */
    EV_ENVS,           /* batch 9: the environments this computer knows (remote/environments.json), to every client: s1 JSON
                          [{id, name, route, platform, machine, last_at (Unix s), last_route}], at most YC_ENVS; s2 JSON
                          [{id, name, config}]: the platforms it keeps (a config whole: the window's libnpf needs it) */
    EV_NOTIFIER,       /* batch 9 (docs/design/remote/remote.md "衔接"), to a remote client: i1 1 it posts the system notifications,
                          0 another remote client does (the one the person used last, within YC_NOTIFY_RECENT). Local windows never
                          get it: they post as they always did */
    EV_ASKPASS,        /* batch 9: made by the client's own SSH link (ui/link_ssh.c), never sent by a core: ssh asks (a password, a key's
                          passphrase, a host key to confirm): seq its number, s1 ssh's words; answered by yc_link_ssh_answer */
    EV_REMOTE_KEY,     /* batch 9: CMD_REMOTE KEY's answer, to the window that asked (this machine's only): s1 the direct key (64 hex);
                          i1 1: SHARE's, s1 the pairing link (ycode://pair/...), or s2 why not;
                          i1 4: FETCH's, s1 the platform's config, s3 {name, id, url, changed, old}, or s2 why not */
    EV_DIRECT_KEY,     /* batch 9 (remote.md "离线直连"), to a "full" device that came through the platform: s1 the host's direct key
                          (64 hex), i1 its port, s2 its LAN addresses (comma-separated): kept with the environment, used when the
                          platform cannot be reached. A device revoked makes the host change the key */
    EV_ENV_CACHE,      /* batch 9 (remote.md "显示缓存"): CMD_ENV CACHE_GET's answer, to the window that asked: s1 the environment, blob
                          its last known projects, threads and their summaries as frames (empty: none) */
    EV_FETCHED,        /* batch 9 (remote.md "用系统应用打开"): CMD_FETCH_FILE's answer, to the window that asked: seq as it asked, s1
                          the file's name, blob its bytes (at most YC_FETCH_MAX); or s2 why not */
    EV_ENV_BACKUP,     /* batch 9 (remote.md "未保存的备份"): CMD_ENV BACKUPS_GET's answer, one per backup, to the window that asked:
                          s1 the environment, s2 the folder there, s3 the file, blob its unsaved text, i1 its base hash */
    EV_HOSTBUILD,      /* CMD_ENV HOSTBUILD's progress and answer, to the windows that asked (this computer's core only): s1 the
                          machine ("linux-x64"), i1 YC_HOSTBUILD_* (CHECKING, DOWNLOADING, READY, FAILED), i2 bytes so far, i3 all of
                          them (0 not known yet); READY s2 the checked file here; FAILED s2 why (a YC_T id), s3 the detail */
    EV_CAPS,           /* to a remote client that said YC_CAP_EARLY, before anything else of its greeting: seq the capability bits
                          chosen (as EV_HELLO's); its frames after it are compact and compressed as chosen, the greeting too
                          (docs/mobile.md: the 87 KB of a phone's first view went plain before EV_HELLO, 0.4 s over a relay) */
    EV_DESK,           /* plan 19 (docs/design/remote/desktop.md): CMD_DESK_OPEN's answer, to the client that asked: seq as it
                          asked; i1 1 a grant, s1 its JSON (libyremote's proto/grant.h "give": token, perms, ttl, number and a
                          share code, or port and psk); i1 0 none, s2 why (a YC_T id: core-desk-off, -busy, -platform...). The
                          token is a secret: never logged, kept by no one but the asking client */
    EV_DESK_VIEWED,    /* plan 19: this machine's desktop viewed now by i1 devices (0: nobody), to the tray (its menu's mark); the
                          windows read RK_DESK instead */
    EV_BOT_NOTE,       /* batch 21 (docs/design/bot/assistant.md BT4, BT7): a bot has something its owner should know now, to every
                          client: ver the bot, project its folder's, thread where (0 none), s1 a line, s2 more (both may be a
                          YC_T id with its words), i1 a toast's tone, i2 1 it asks something (ask_owner). A window looking elsewhere posts
                          it as a system notification */
    EV_SRV_ASK,        /* plan 22 (docs/design/remote/servers.md SV5): a server's connection asks, to the clients that may answer
                          (full): seq its number, i2 1 open, 0 over (answered elsewhere, its connection gone): the dialog goes;
                          open: i1 YC_SSH_ASK_* (proto/sshtext.h), s1 the server, s2 ssh's words, s3 JSON {server, login, title (the
                          conversation's), command, user, host, path, type, print, again (the answer before was not taken)} */
    EV_SRV_LINK,       /* plan 22 (servers.md SV15): CMD_SRV_LINK BEGIN's answer, to that window: seq as asked; i1 1: s1 ssh's arguments
                          (options, the target last), s2 the environment's entries for its askpass, \x1f between each; i1 0: i2 why
                          (YC_SSH_*), s1 ssh's line or a YC_T id (may be NULL) */
    EV_SPACES,         /* batch 23 (docs/design/product/spaces.md SP2): every space, first to last: blob a line each "id \t name \n", empty with
                          none; before the EV_PROJECTs of a greeting, then whenever one changes. A core of before has never sent it:
                          the window shows nothing of spaces */
    EV_SPACE_DONE,     /* batch 23: CMD_SPACE's answer, to the client that asked: seq its, ver the space (NEW: its new id), i1
                          YC_SPACE_OK or why not */
    EV_TREES,          /* plan 25 (docs/design/worktree/agent-made.md AW2): thread, the worktrees attached to it besides its own: blob
                          proto/trees.h's lines, empty when none is left; sent when one changes, and for each thread that has some
                          when a client is greeted */
    EV_GROUP,          /* plan 26 step 3 (docs/design/group/group.md PG1): a project group's members: project the group, blob a line each "id \t name \n" in
                          their order, empty with none; one not among the projects was taken off the list. After its EV_PROJECT */
    EV_GROUP_DONE,     /* CMD_GROUP's answer, to the client that asked: seq its, project the group (NEW: the one made), i1 YC_GROUP_OK or why not,
                          s1 what the system said (FAILED) */
    EV_BOT_PACK,       /* plan 29 BR6 (core/bot/botmove.c): CMD_BOT_PACK's answer, to the client that asked: seq its, i1 YC_BOTPACK_*: OUT blob the bot
                          (core/bot/botpack.h's JSON), i3 how many things could not be taken along; IN ver the bot made, s1 its name, s2 the
                          agent it runs on when that is not the one it ran on (NULL the same), i2 its automations (all off), i3 those not
                          taken; FAILED s1 why (a YC_T id) */
    EV_LEAD,           /* plan 30 (docs/design/lead/worklist.md; core/lead/lead.c): a project's list of work in short, for where the list itself
                          (RK_LEAD) is not looked at: project it, thread its main conversation (0 none), i1 YC_LEAD_*, i2 how many are being
                          done, i3 how many go no further without the person (one they took over or halted: only where another one waits for it),
                          seq the unfinished in all, ver those they are to look at, base
                          YC_LEADF_*, s1 the one that came to wait for them last ("since \t item \t YC_WAIT_* \t title": Unix s; item 0: the list
                          itself, that stopped), but for what they did themselves (taken over, halted) and what its conversation asks (its own
                          EV_SUMMARY says that); NULL none. One for each project that has a list, when a client is greeted and when one of these changed */
    EV_LEAD_DONE,      /* CMD_LEAD's, CMD_WORK's answer, to the client that asked: seq its, project, ver the item (the first one added), i1
                          YC_LEADNO_OK or why nothing was done; DIRTY, MAYBE: s1 the files, a line each (at most YC_LEAD_UNSAVED), i2 how many in all;
                          HELD: s1 what they had said */
    EV_TOOLS,          /* the files and the ports of a remote environment's machine (docs/remote.md "文件和端口"), CMD_TOOLS's other way, to
                          the client whose they are: i1 YC_TOOLS_*, i2 the channel (YC_TOOLCH_*), seq its opening */
    EV_KINDS           /* not a kind: the count, for proto/route.c's table */
};

/* UI -> core */
enum {
    CMD_NONE = 100,
    CMD_ADD_PROJECT,       /* s1 path; ver the space it goes into (batch 23), 0 none (one set aside: back in its own) */
    CMD_REMOVE_PROJECT,    /* project */
    CMD_NEW_THREAD,        /* project, s1 agent id, i1 use worktree, s2 its first message, s3 that message's files (as CMD_PROMPT's s2),
                              s4 the draft's choices of the agent's options, JSON {"model": "opus", ...}, in effect from the first turn:
                              the UI's draft becomes a thread when its first message is sent (no s2: only made); "bot_home": true in
                              them, in a bot's home without a main conversation: it becomes that (docs/design/bot/page.md P1); "keeps": true:
                              it is its project's main conversation from its first message on, whoever was (plan 30, CMD_LEAD's KEEPER) */
    CMD_DELETE_THREAD,     /* thread; i1 1: its worktree too, when ycode made it and no other thread uses it (RK_WTSUMMARY):
                              snapshotted, removed, its branch deleted only when it has nothing of its own; i1 2: the
                              branch deleted even so (the dialog's "and its branch", its commits with it). s1 the attached
                              worktrees that go too, "12 15!" (!: its branch as i1 2); one another thread uses stays */
    CMD_SET_AGENT,         /* thread, s1 agent id; one that has talked gets it as its next message's (G20: EV_AGENT_NEXT; the
                              switch, core.c's switch_agent, when that message is sent; its own agent again: none); s2 a model of
                              that agent's, set from its next start (the model menu's other agents) */
    CMD_PROMPT,            /* thread, s1 text, s2 JSON array of attached file paths (absolute) or NULL */
    CMD_CANCEL,            /* thread */
    CMD_PERMISSION,        /* thread, seq, s1 option id (NULL: cancelled) */
    CMD_SET_CONFIG,        /* thread, s1 config id, s2 value */
    CMD_RENAME_THREAD,     /* thread, s1 title */
    CMD_REVERT,            /* thread, i1 turn: files and conversation back to just after that turn; seq 1: the conversation only,
                              the files stay as they are; 2: in a new session; 4: the files as they were before the last going back
                              (RK_TURNFOLDERS' rows with turn 0; the conversation stays as it is) */
    CMD_REFRESH_AGENTS,
    CMD_GIT_COMMIT,        /* thread the root (a folder's commands name its root: EV_PROJECT i1, EV_THREAD i3), s1 message, s2 the files to commit (one a line; NULL: what is staged, else every change),
                              i1 GIT_COMMIT_*; EV_GIT_DONE */
    CMD_GIT_PUSH,          /* thread the root */
    CMD_GIT_DISCARD,       /* thread the root, s1 path: back to HEAD in the staging area and the working tree; EV_GIT_DONE */
    CMD_GIT_SWITCH,        /* thread the root, s1 a branch or tag, i1 YC_SWITCH_* (below); EV_GIT_DONE, then the threads on that folder take the branch */
    CMD_GIT_PULL,          /* thread the root: pull (fast-forward only); EV_GIT_DONE */
    CMD_GIT_FETCH,         /* thread the root: fetch every remote; EV_GIT_DONE */
    CMD_GIT_MESSAGE,       /* thread the root, s2 the files (as CMD_GIT_COMMIT's): a commit message written by an installed agent
                              (Claude Code's haiku, else Codex; YCODE_TEXT_CMD in tests) from their diff; EV_GIT_DONE s1 it */
    CMD_GIT_PR,            /* thread the root: `gh pr create --fill --web`, the pull request's page opened to confirm; EV_GIT_DONE */
    CMD_GIT_STAGE,         /* thread the root, s1 path, s2 the staging area's new text for it (NULL: out of the staging area) */
    CMD_TERM_OPEN,         /* thread: the root the shell is for (a project's folder or a worktree: its threads share its shells), not a
                              thread; i3 the terminal (0..YC_TERMS-1), i1 cols, i2 rows, seq the UI's generation for it: echoed in its
                              events, so an old shell's exit is not taken for the one that replaced it; s1 a command line to run
                              instead of the shell (a run configuration), s2 its folder (relative), s3 its environment (as EV_RUN_CONFIGS);
                              ver the offset of its output the client holds; s4 the run configuration's name (RK_TERMS). s1 NULL and s2
                              a server's id (RK_SERVERS): its terminal, ssh there (plan 22). base (plan 25): another root of the same
                              project the shell starts in (an attached worktree; a member of the project group), 0 the root's own folder. A shell
                              running there already is not opened again: the
                              client is attached to it and sent what it lacks of the last YC_TERM_RING bytes (core/term/termhost.c) */
    CMD_RUN_CONFIGS,       /* thread the root: to edit them, .ycode/run.json written first when there is none; EV_RUN_CONFIGS */
    CMD_TERM_INPUT,        /* thread the root, i3, s1 bytes (i1 of them); seq 1: the emulator's reply to the shell's query (cursor
                              position, device attributes, colors), not typed: it takes no size, and from a client not holding
                              the size it is dropped (the shell gets one answer, the one whose grid it has) */
    CMD_TERM_ACK,          /* thread the root, i3, seq the generation, ver: the UI has taken the output up to this offset. The core stops
                              reading a shell that is YC_TERM_CREDIT ahead and goes on once it is half that; the UI answers
                              each time the output crosses a multiple of YC_TERM_ACK_STEP */
    CMD_TERM_RESIZE,       /* thread the root, i3, i1 cols, i2 rows; seq 1: the client takes the shell's size (its terminal got focus).
                              Several clients on one shell: the PTY has the size of the one that last typed, opened a fresh
                              emulator on it or took it on focus; another's grid is noted for when it does, and a client attaching
                              again (CMD_TERM_OPEN ver > 0, after a reconnect) does not take it (core/term/termhost.c claim) */
    CMD_TERM_CLOSE,        /* thread the root, i3 */
    CMD_SAVE_FILE,         /* thread the root, s1 path relative to its folder, s2 the whole text (i1 bytes): written to a
                              temporary file beside it, then renamed over it */
    CMD_FILE_OP,           /* thread the root, i1 FILE_OP_*, s1 path, s2 the new path (rename, move) or the folder (copy, import); paths relative,
                              inside the folder (but an import's s1) */
    CMD_SEARCH_REPLACE,    /* thread the root, s1 query, s2 the replacement ($0..$9 for a regex's groups), i1 YC_SEARCH_* flags,
                              s3 Include \t Exclude (as RK_SEARCH's) */
    CMD_BACKUP_SAVE,       /* thread the root, s1 path, s2 the document's unsaved text (NULL: no backup any more; backup.c), i1 the hash of the disk text (park.c's base_hash) it was made over */
    CMD_FORMAT,            /* thread the root, seq request, s1 path relative to its folder, s2 the editor's text: through the
                              language's formatter (format.c); EV_FORMATTED */
    CMD_UI_STATE_SAVE,     /* s1 JSON of the window: tabs, sidebar (the core keeps it, it does not read it); s2 an environment's id:
                              the window's state for that remote environment (batch 9: kept by this computer's core) */
    CMD_SUB,               /* the key (as EV_RES's), i3 YC_PRIO_* | RES_FRESH, ver the version the UI holds (0 none): subscribes, or
                              changes the priority. Answered with EV_RES: RES_SNAP, or RES_SAME when the UI's version is current */
    CMD_UNSUB,             /* the key: the UI does not use it any more */
    CMD_HELLO,             /* i1 YC_PROTO_VERSION: the first command; EV_HELLO. s2 the client's name ("local", "tray"; "raise": a
                              second launch that only asks for CMD_RAISE: not greeted, not a window), i2 its process id; i3 the
                              oldest protocol it speaks (0: i1 only), ver its capability bits (YC_CAP_*), s3 its build */
    CMD_QUIT,
    CMD_SETTINGS_SET,      /* s1 a setting's key, s2 its value as JSON (NULL: back to its default), seq the client's own count;
                              EV_SETTINGS. The core keeps them, it reads only its own keys (core/settings.c) */
    CMD_REVIEWED,          /* thread, i1 turn (0: whichever): its changes were looked at, it waits for review no more */
    CMD_ATTACH_IMAGE,      /* a picture pasted into a composer: blob its PNG (nblob bytes, at most YC_ATTACH_MAX), thread the
                              composer's (0 a draft: project its project), seq the UI's own count; EV_ATTACHED. i1 1: the
                              blob is pasted text too long for the message (YC_PASTE_ATTACH), kept as a .txt; 2: a file of a remote window's
                              computer (dropped, pasted), s1 its name: kept in attachments/<hash>/<name> */
    CMD_QUEUE,             /* thread, i1 YC_QUEUE_*, seq the queued message's id, s1 its new text (edit); EV_QUEUE */
    CMD_FORCE_STOP,        /* thread: its agent ended (it did not stop when asked, EV_STATUS i2), the turn with it */
    CMD_NO_AUTO_CONTINUE,  /* thread: the turn that hit its usage limit is not continued when the limit resets */
    CMD_IMPORT_THREAD,     /* s1 a session file (an RK_IMPORTS line's), s2 its agent, s3 its folder (in a project, or under one), s4 the
                              session: a thread of it, its items read from the file, the session kept to go on with; EV_THREAD */
    CMD_THREAD_MARK,       /* thread, i1 YC_MARK_*, seq its value (pinned, archived: 0 / 1; snooze: until, Unix s, 0 none); EV_MARKS.
                              YC_MARK_UNREAD: 1 its last turn's end not looked at (to review again), 0 looked at; EV_SUMMARY */
    CMD_TERM_DETACH,       /* thread the root, i3: this client stops getting the shell's output (it reads on into its ring; a
                              CMD_TERM_OPEN again attaches it, from the offset it holds) */
    CMD_PING,              /* a client's link asks the core whether it still answers (ui/link_socket.c, each 5 s); EV_PONG. i1 the
                              seconds events have waited for its window to take them (0: none waits): a window stuck (core/clients.c) */
    CMD_AGENT_ACCOUNT,     /* i1 1: an account added: s1 the CLI's agent (Claude Code, Codex), s2 its name, s3 its config folder,
                              i2 1 (Claude Code) it reads the person's global instructions; i1 4: so does the account s1 from now on;
                              i1 2: a provider added or changed: s1 its entry, JSON {id (none: a new one), name, base, url, key
                              (none or empty: the one it has), wire, models_url, models}; i1 0: s1 a profile of agents.json
                              removed; i1 3: an agent, s1 {id (a built-in's: its switch, args, env; a custom one's; none: a new ACP agent),
                              name, command, args, env, enabled}. RK_AGENTS changes (core/agent/accounts.c) */
    CMD_AGENT_AUTH,        /* s1 a subscription agent (Claude Code, Codex, an account of theirs): i1 0 its state, 1 log in (s2 how:
                              Claude "claudeai" / "console" / "sso", Codex "chatgpt" / "chatgptDeviceCode" / "apiKey" with s3 the key),
                              2 the code its sign-in page gave (s2), 3 cancel the login, 4 log out; EV_AGENT_AUTH */
    CMD_PROVIDER_MODELS,   /* a provider's models listed: seq the client's, s1 its base URL, s2 its key (empty: the stored one of
                              agent s3), s4 where its list is (empty: guessed); EV_PROVIDER_MODELS (core/agent/providers.c) */
    CMD_GIT_CANCEL,        /* thread the root: its push, pull or fetch running (or waiting) stopped; EV_GIT_DONE says so (C5) */
    CMD_WORKTREE,          /* thread whose worktree could not be made: i1 1 try again, 2 run in the project's folder instead
                              (its waiting message goes then); a stop (CMD_CANCEL) while it is made cancels it; the others: YC_WT_*.
                              ver (plan 25): one attached to it instead of its own (EV_TREES' id): APPLY (seq 1 with its changes), UPDATE,
                              MERGE_ABORT, ADOPT, DELETE (seq 1: its branch too). ADOPT with ver 0: s1 a worktree's folder git lists and
                              ycode has not registered, project whose */
    CMD_REVEAL,            /* s1 a folder (a worktree no thread uses: it has no root), shown in the file manager */
    CMD_BOT_CREATE,        /* s1 its name (yc_bot_name_ok), s2 its agent, s3 who it is (its background): a bot made with its home (folder,
                              project); i1 YC_BOTNEW_*, s4 its owner's language ("zh-CN"), for MEET */
    CMD_BOT_DELETE,        /* ver the bot: its record and project go, its folder to the trash */
    CMD_BOT_PAUSE,         /* ver the bot, i1 1 paused: its triggers off (what falls due meanwhile is caught up or missed after) */
    CMD_BOT_HOME_NEW,      /* ver the bot: its main conversation set aside (kept, in its list); the next one its draft makes is the new one,
                              and the old one's queued messages go to it. Refused while the old one works */
    CMD_BOT_MEMORY,        /* ver the bot (its home), i1 YC_MEMCMD_*: ACCEPT / DROP i2 a pending line's id; EDIT s1 a fact's line, s2 its new
                              line ("" takes it out); FORGET s1 a fact's line; UNDO i2 a history row's id (docs/design/bot/memory.md M3);
                              TIDY a tidy-up now; TIDY_AUTO i2 1 one each night (M4) */
    CMD_AUTOMATION_SET,    /* ver the automation (0 a new one), s1 JSON {bot, name, prompt, schedule (5 fields of cron), grace (minutes),
                              enabled, precheck (a shell command; not 0 skips the run)}; a bad one refused with a toast */
    CMD_AUTOMATION_DELETE, /* ver the automation (its runs with it) */
    CMD_AUTOMATION_RUN,    /* ver the automation: run now */
    CMD_CONFLICT_TAKE,     /* ver a root, s1 a file in it, i1 the conflict's index, seq YC_TAKE_* (text/conflict.h): resolved in the
                              file; none left, `git add` (F7) */
    CMD_GIT_STASH,         /* F7's stash: ver a root, i1 YC_STASH_*; PUSH s1 a message (may be NULL; untracked files too), APPLY / POP /
                              DROP s1 a "stash@{N}" (a toast says how it went; RK_STASHES again) */
    CMD_EXPORT_THREAD,     /* thread, s1 an absolute path: its conversation written there as Markdown (F9); a toast says how it went */
    CMD_THEME_NEW,         /* S6: a sample theme file written in <data>/themes, the folder shown */
    CMD_THEMES_REVEAL,     /* S6: <data>/themes shown in the file manager */
    CMD_MCP,               /* batch 8 step 5: i1 YA_MCP_*: SET blob a server's JSON (a value "•••": kept); DELETE / ENABLE s1 its
                              name, i2 on; IMPORT s1 a server of Claude's own, s2 its file, s3 its project (NULL the top) */
    CMD_SKILL,             /* batch 8 step 4 (J31): i1 YC_SKILL_*: STAGE s1 a git URL or a folder, i2 1 the project's (ver its root);
                              INSTALL / DISCARD s1 the staged folder; REMOVE s1 a name ycode installed */
    CMD_DIRECT,            /* batch 8 J12: thread, s1 a role's (or agent's) id, s2 the task: its thread started by ycode itself */
    CMD_TAKEOVER,          /* batch 8 J18: thread, a thread sent out taken by the person: its composer back, its driver told */
    CMD_ROLE,              /* batch 8: i1 YC_ROLE_*: SET blob a role's JSON object; DELETE s1 its id; AGENT s1 an agent, s2 its
                              "good at", i2 may be called; BOT_AGENT (P5b) s1 a role, s2 the agent it runs on now */
    CMD_STORAGE,           /* worktree step 6: i1 YC_STORE_*, ver a worktree's row, s1 a loose folder's path (TRASH), seq KEEP's value */
    CMD_BG_STOP,           /* thread, s1 a background task's id (EV_SUMMARY's lines; one marked stoppable): stopped by its agent (F5) */
    CMD_BYE,               /* batch 11: the window goes (closed, not crashed); its connection ends after it (core/clients.c) */
    CMD_RAISE,             /* batch 11: s1 as EV_RAISE's: the windows connected are asked to come to the front */
    CMD_CONTINUE,          /* batch 12 J50: thread, cut off when ycode quit: its session resumed and told to go on;
                            * or stopped as another account's (its last error's title "account-stop"): its message sent again, going on with this one */
    CMD_INTERRUPTED,       /* batch 12 J50, the core's own (deferred until its items are in): a thread found cut off at start */
    CMD_BOT_CHANNEL,       /* bot step 3: ver the bot, i1 1 deletes, s1 JSON {id (0 new), kind, fields {key: text or bool} (a secret: set only), owner, members [ids], enabled} (chanhost.c) */
    CMD_BOT_LIMITS,        /* batch 12 J51: ver the bot, s1 its home's unattended settings, JSON {auto, still_ask [..], resume, turns, minutes,
                              tokens_k} (0: the setting's); EV_BOT's blob has them back */
    CMD_HANDBACK,          /* batch 12 J53: thread, one the person took over: driven again by the thread that started it, which is
                              told what happened meanwhile */
    CMD_BOT_PROJECTS,      /* batch 12 J55: ver the bot, s1 where its home's threads may work, JSON {all, ids [project ids]}; EV_BOT's
                              blob has it back ("projects" in it) */
    CMD_SYNTAX,            /* Y4 (docs/design/editor/custom-syntax.md): i1 YC_SYNTAX_*: NEW a sample language file written in
                              <data>/syntaxes and shown; REVEAL the folder shown */
    CMD_USAGE,             /* batch 13 (docs/design/product/usage.md Q6): the usage statistics' index looks for changed session files
                              now (the Usage page opened); i1 1: built again from nothing */
    CMD_QUOTA,             /* batch 13 (usage.md Q9): s1 a profile ("": every one shown), its quota asked now (a person's refresh;
                              at most every YC_QUOTA_MANUAL seconds a profile) */
    CMD_QUOTA_TEST,        /* batch 13 step 5: the provider dialog's "Test": seq the client's, s1 the profile as edited, JSON {id (its stored key
                              and credential when not given), url, key, quota {...}, quota_cred} asked once, nothing saved; EV_QUOTA_TEST */
    CMD_THREAD_SEEN,       /* batch 14 D1: thread, i1 the turn the person has seen the end of (its project's EV_PROJECT_SUMMARY) */
    CMD_PROJECT_MOVE,      /* batch 14 D1: project, ver the project it goes before (0 the end): the projects' order (EV_PROJECT i3) */
    CMD_PROJECT_ICON,      /* batch 14 D6: project, s1 a picture's whole path to show for it, "-" its initials, NULL found in its folder
                              again (RK_PROJECT_ICON); "=text" (12-10) a name of the person's in place of its initials, at most
                              YC_TILE_LABEL characters (EV_PROJECT s3) */
    CMD_TRANSLATE,         /* docs/design/agent/translation.md: thread, seq an agent's reply (IT_TEXT), s1 the language to translate into
                              ("zh-CN"), i1 YC_TRANSLATE_START (a kept one with the same text used, else translated) or YC_TRANSLATE_STOP;
                              RK_TRANSLATION shows it, RK_TRANSLATIONS lists the kept ones. i1 YC_TRANSLATE_SEND_*: a message
                              of the person's whose translation before it was sent failed (translation-send.md TS4) */
    CMD_UPDATE,            /* the in-app update (core/update/update.c): i1 YC_UPDATE_*; RK_UPDATE shows where it is */
    CMD_DIRECT_TEST,       /* api-client.md AP2: s1 a profile (or a direct endpoint's id) asked once, directly; RK_AGENTS's "direct"
                              shows testing, then what it found (core/agent/direct.c) */
    CMD_TRANSLATE_TEXT,    /* translation-select.md SL3: s1 the language, s2 a selection's text (cut at YC_SELTR_IN, at a character), i1
                              YC_TRANSLATE_START (i2 1: the client cut it) or YC_TRANSLATE_STOP (s3 its key's path); RK_TEXT_TRANSLATION at yc_seltr_path's shows it */
    CMD_BRIDGE,            /* batch 9 (docs/design/remote/remote.md): the first frame of a connection that carries a remote client (the
                              SSH bridge, `ycode --bridge`; the remote host's helper, `ycode --remote-host`), before that client's own
                              CMD_HELLO: s1 the core's token, s2 the route ("ssh", "npf"), s3 the device's key fingerprint (npf; NULL
                              by SSH), i1 the YC_SCOPE_* it is let in with (VIEW or FULL). s4 the build this machine is to run now (the
                              bridge's; NULL: it is not one an SSH window installed): a core of another one installed so ends once idle;
                              i3 1: a service waits for the data folder: this core ends once idle. Not valid later, nor from a client */
    /* new kinds go at the end (both enums; before CMD_KINDS): a core and a client of different builds number them the same (YC_PROTO_VERSION) */
    CMD_ENV,               /* batch 9 (remote.md "环境目录"), to the window's own core: i1 YC_ENV_*: SET s1 an environment's JSON
                              ({id ("" a new one), name, route ("ssh:<target>"), platform}); DELETE s1 its id (its window's state,
                              its display cache with it); SEEN s1 its id, s2 the machine id its core said, s3 the route it was
                              reached by (its "last connected"; a first one keeps the machine id: another one later is a changed
                              identity, the window refuses it). EV_ENVS */
    CMD_UI_STATE_GET,      /* batch 9: s2 an environment's id: the window's state kept for it (CMD_UI_STATE_SAVE s2), as EV_UI_STATE */
    CMD_REMOTE,            /* batch 9: this machine as a remote host, i1 YC_REMOTE_*: APPLY remote/host.json changed (`ycode remote
                              enable`): read again, its helper started or ended to match; ENABLE (i2 a port, 0 kept) / DISABLE: written so
                              first; KEY: the direct key told (EV_REMOTE_KEY) */
    CMD_DEVICE,            /* batch 9: i1 YC_DEVICE_*: SCOPE s1 a device's key, i2 the most it may (YC_SCOPE_VIEW / FULL, 0 as it comes);
                              REVOKE s1: not let in any more, its connections ended now; FORGET s1: its record gone (let in again) */
    CMD_FETCH_FILE,        /* batch 9: thread a root, s1 a file in it (relative), seq the window's count: its bytes for the window's
                              own computer (opened there with its system app; the core is another machine's); EV_FETCHED */
    CMD_UPLOAD,            /* batch 9 (transport.md "客户端 → core"): on the bulk channel, seq its number, blob a whole command's frame
                              (plain): kept until CMD_UPLOADED claims it */
    CMD_UPLOADED,          /* on the main channel, in the command's place: seq the upload's number. The core runs that command now,
                              or waits for its upload (YC_UPLOAD_WAIT s; the commands after it wait too, in order) */
    CMD_DESK_OPEN,         /* plan 19: a one-time grant to view this core's machine's screen (EV_DESK): seq the client's count, s1 the
                              viewer's libnpf key (64 hex; "" any: a direct session), i2 the permissions wanted (libyremote's YR_PERM_*,
                              0: 63; the files, 64, and ports, 256, only when named; capped by the client's grade: VIEW sees only), s2 the
                              viewer's device name */
    CMD_DESK,              /* plan 19, this machine's windows only: i1 YC_DESK_*: ALLOW i2 1/0 (the remote desktop allowed here),
                              DROP (every viewer's session ended) */
    CMD_BOT_ANSWER,        /* batch 21 BT7: ver what a bot asked (RK_BOT's asks), i1 YC_ANSWER_*: REPLY i2 one of its options (-1 none), s1 the
                              owner's own words then; DISMISS a question not answered; ACCEPT, REFUSE an automation it wants made,
                              changed or deleted */
    CMD_SRV,               /* plan 22: the servers this core's machine knows (core/ssh/servers.c), i1 YC_SRV_*: SET s1 JSON {id (the
                              client's own new one: letters and digits, or a server's), then the fields that change: name, alias,
                              user, host, port, auth, key, jump, group, tag, level, sudo_ask, write_ask, own_ssh, note, rules,
                              projects}; DELETE s1 its id; IMPORT s1 JSON [a Host name of the ssh configuration, ...], s2 a group;
                              TEST s1 its id (RK_SERVER's "test" shows it); STOP s1 its id; FORGET s1 its id: its password */
    CMD_SRV_ANSWER,        /* plan 22: EV_SRV_ASK's: seq its number, i1 1 answered (s1, never logged or kept), 0 cancelled; i2 1 kept in the
                              core's memory until it ends */
    CMD_SRV_LINK,          /* plan 22 SV15, to the window's own core: its ssh link to a server (an environment "srv:<id>"), seq the link's
                              attempt, i1 YC_SRV_LINK_*: BEGIN s1 the server (EV_SRV_LINK answers), IN logged in, END s1 ssh's last words,
                              i2 its exit status (0: ended by the person) */
    CMD_SRV_FILE,          /* plan 22 step 4 (core/ssh/sshfile.c): files on a server, i1 YC_SRVF_*: UPLOAD s1 the server's id, s2 the path there, s3
                              the one on this core's machine, i2 1 replaces what is there; DOWNLOAD the same the other way; MKDIR s2; RENAME s2 to
                              s3; REMOVE s2 (a file, a link, an empty folder); STOP i2 a transfer's id; CLEAR i2 an ended one's, 0 all */
    CMD_SPACE,             /* batch 23 (spaces.md SP2): a space, seq the client's (EV_SPACE_DONE), i1 YC_SPACE_*: NEW s1 its name, s2 its projects,
                              JSON [id, ...] (NULL none), base the space it goes before (0 last); RENAME ver, s1; MOVE ver, base; SET ver,
                              s2: its projects are these; DISBAND ver: its projects in none */
    CMD_PROJECT_SPACE,     /* batch 23: project, ver the space it goes into (0 none), base the project it goes before (0 last) */
    CMD_PICTURE,           /* plan 24 (markdown-insert.md MI4): a picture pasted into a Markdown file: thread the root, s1 the file's path (relative), seq
                              the client's, blob its PNG (at most YC_ATTACH_MAX). Written near the file under a name of its own; EV_FILE_OP answers
                              (FILE_OP_PICTURE, seq) */
    CMD_INTRO,             /* plan 26 step 2 (docs/design/group/intro.md; core/agent/intro.c): what a project is, project it, i1 YC_INTRO_*: SAY i2 the
                              line, s1 the person's words for it (theirs from now on, "" says nothing); GIVE_BACK i2 a line back to what is
                              written by itself; WRITE all of them written (again), s1 the language ("" the interface's); STOP */
    CMD_GROUP,             /* plan 26 step 3 (group.md PG1; core/group/group.c): a project group, seq the client's (EV_GROUP_DONE), i1 YC_GROUP_*: NEW s1 its
                              name, s2 its members (a JSON array of project ids, in their order), ver the space it goes into, 0 none; SET s2
                              the members of project from now on, s1 its name (NULL as it is). Deleted by CMD_REMOVE_PROJECT: its folder to the trash, its conversations
                              gone, its members untouched */
    CMD_BOT_SKILL,         /* plan 29 BR2 (core/bot/botskill.c): ver the bot, i1 YC_BSKCMD_*, s1 the skill's name, thread what was looked at: its waiting
                              version's "at" (ACCEPT, REFUSE; 0 whatever waits), its change's (UNDO). DELETE: one its owner installed to the trash */
    CMD_BOT_PACK,          /* plan 29 BR6 (core/bot/botmove.c): a bot moved to another computer, the window between the two cores: seq the client's
                              (EV_BOT_PACK), i1 YC_BOTPACK_OUT ver the bot; YC_BOTPACK_IN blob what the other core gave: made here (bots turned
                              on when they are off: it is the person's doing) */
    CMD_BOT_LOOK,          /* plan 29 BR7 (core/bot/look.c): ver the bot, i1 YC_LOOK_*: NOW it has a look (nothing new since the last: nobody is
                              sent); GO, NO thread one of its suggestions (RK_BOT_HOME): to its main conversation as the owner's words; not wanted */
    CMD_LEAD,              /* plan 30 (core/lead/lead.c): project's list of work, made when it has none; seq the client's (EV_LEAD_DONE), i1 YC_LEADCMD_*:
                              KEEPER thread the main conversation from now on (0 none); SET s1 JSON of what changes: {"together": how many at
                              once, "who": {"role" or "agent", "model", "thought_level", "mode"} (null: as the person starts their own)};
                              MODE i2 YC_LEAD_HAND, _AUTO; PAUSE i2 1 nothing new starts, 0 it goes on */
    CMD_WORK,              /* plan 30 (core/lead/lead.c): an item of project's list, by the person: seq the client's (EV_LEAD_DONE), ver the item, i1
                              YC_WORKCMD_*: SET s1 what set_work takes (core/lead/workargs.c), theirs: ver not used. SAY s1 to the one who does it: it
                              goes on with that. AGREE s1 the command it waits for them to agree to, as they were shown it. HAND (core/lead/
                              handover.c) thread a conversation of theirs, an item from now on: ver not used; i2 YC_HAND_*, their answer to MAYBE and HELD */
    CMD_TOOLS,             /* the files and the ports of this core's machine for a remote client (docs/remote.md "文件和端口"; core/remote/tools.c):
                              i1 YC_TOOLS_*, i2 the channel (YC_TOOLCH_*), seq the channel's opening (the client counts them; what is of
                              another one is dropped), blob the channel's bytes (libyremote's messages: the core does not read them).
                              Only after a hello that chose YC_CAP_TOOLS. FULL's: whoever has it has terminals there */
    CMD_KINDS              /* not a kind: the count, for proto/route.c's scope table */
};

/* CMD_TOOLS, EV_TOOLS i1. OPEN (client): the channel wanted; OPENED or REFUSED (i3 YC_TOOLNO_*) answers. BYTES: both ways, once it is
 * open, within what the other side has taken (proto/toolflow.h). TAKEN: ver all of the opening's bytes taken so far. CLOSE: no more of
 * it (either; the core's when what serves it went: opened again when it is wanted). PING (client) i3 a number; PONG gives it back: the
 * round trip; RTT (client) i3 what it was, ms, for the other way's rate */
enum { YC_TOOLS_OPEN = 1, YC_TOOLS_OPENED, YC_TOOLS_REFUSED, YC_TOOLS_BYTES, YC_TOOLS_TAKEN, YC_TOOLS_CLOSE, YC_TOOLS_PING, YC_TOOLS_PONG, YC_TOOLS_RTT };
enum { YC_TOOLCH_FILES = 0 /* the files' bytes: behind everything else */, YC_TOOLCH_FS /* requests, answers */, YC_TOOLCH_FWD /* the ports */, YC_TOOLCHS };
enum { YC_TOOLNO_SCOPE = 1 /* this device may only look */, YC_TOOLNO_BUSY /* not now: tried again later */, YC_TOOLNO_CANNOT /* this build has none */ };
enum { YC_LOOK_NOW, YC_LOOK_GO, YC_LOOK_NO };   /* CMD_BOT_LOOK */
/* a bot's last look, how it went (RK_BOT_HOME's look.state): suggested (maybe nothing); nothing new, nobody sent; not come to its end:
 * its time or tokens, an error (note), stopped by the person; no main conversation yet; no agent that can only read (Claude Code, Codex) */
enum { YC_LOOKED_DONE, YC_LOOKED_SAME, YC_LOOKED_LATE, YC_LOOKED_FAILED, YC_LOOKED_STOPPED, YC_LOOKED_NO_HOME, YC_LOOKED_NO_AGENT };
enum { YC_BOTPACK_FAILED, YC_BOTPACK_OUT, YC_BOTPACK_IN };   /* CMD_BOT_PACK, EV_BOT_PACK */

/* an automation's run (RK_BOT's status, bot_runs.status): going; done; its turn failed or was stopped; missed (past its
 * grace); skipped (its check said not 0); unknown (going when the core went: not run again); limited (its bot's hour) */
enum { YC_MCP_SET = 1, YC_MCP_DELETE, YC_MCP_ENABLE, YC_MCP_IMPORT, YC_MCP_TEST, YC_MCP_OWN, YC_MCP_LOGIN, YC_MCP_LOGIN_CANCEL };   /* LOGIN (J45): s1 a Codex agent, s2 its server */
enum { YC_MCP_LOGIN_NONE = 0, YC_MCP_LOGIN_STARTING, YC_MCP_LOGIN_WAITING, YC_MCP_LOGIN_DONE, YC_MCP_LOGIN_FAILED };   /* RK_MCP's "login" state */   /* OWN (J43): s1 "claude" / "codex", s2 a name of its own, i2 1 on */   /* CMD_MCP's ops (TEST: s1 a library server's name) */
enum { YC_SKILL_STAGE = 1, YC_SKILL_INSTALL, YC_SKILL_DISCARD, YC_SKILL_REMOVE, YC_SKILL_ENABLE, YC_SKILL_UPDATE, YC_SKILL_UPDATE_APPLY };   /* CMD_SKILL's ops (STAGE s2: a role's own; ENABLE s1 a name, i2 on) */   /* CMD_SKILL's ops */
enum { YC_CH_CONNECTING, YC_CH_CONNECTED, YC_CH_BAD_CREDENTIALS, YC_CH_ERROR };   /* a bot's channel's state (RK_BOT_CHANNELS; an adapter's STATE: ERROR backs off, BAD waits) */
enum { YC_ROLE_SET = 1, YC_ROLE_DELETE, YC_ROLE_AGENT, YC_ROLE_BOT_AGENT };   /* CMD_ROLE's ops */
enum { YC_STORE_KEEP = 1, YC_STORE_DELETE, YC_STORE_RESTORE, YC_STORE_TRASH };   /* CMD_STORAGE's ops */
/* a bot's memory (core/bot/memory.c): who changed it (a history row's "by"); the window's edits (CMD_BOT_MEMORY) */
enum { YC_MEMBY_OWNER, YC_MEMBY_BOT, YC_MEMBY_AUTO, YC_MEMBY_AGENT, YC_MEMBY_UNDO, YC_MEMBY_TIDY, YC_MEMBY_CHANNEL, YC_MEMBY_INTERRUPTED };
enum { YC_MEMCMD_ACCEPT, YC_MEMCMD_DROP, YC_MEMCMD_EDIT, YC_MEMCMD_FORGET, YC_MEMCMD_UNDO, YC_MEMCMD_TIDY, YC_MEMCMD_TIDY_AUTO };   /* TIDY: now; TIDY_AUTO i2 1 each night */
enum { YC_BSKCMD_ACCEPT, YC_BSKCMD_REFUSE, YC_BSKCMD_OFF, YC_BSKCMD_ON, YC_BSKCMD_DELETE, YC_BSKCMD_UNDO };   /* CMD_BOT_SKILL */
/* what a bot asks its owner (core/bot/asks.c; RK_BOT's asks): a question of its own, or an automation it may not make, change or
 * delete by itself; how it stands; how it is answered (CMD_BOT_ANSWER) */
enum { YC_ASK_QUESTION, YC_ASK_AUTO,
       YC_ASK_PURPOSE };   /* BT9: who it is, in words of its own (detail) */
enum { YC_BOTNEW_MEET = 1, YC_BOTNEW_NUMBER = 2 };   /* CMD_BOT_CREATE's i1: it speaks first; its name is nobody's choice: a number after it when taken */
enum { YC_ASKED_OPEN, YC_ASKED_ANSWERED, YC_ASKED_REFUSED, YC_ASKED_EXPIRED, YC_ASKED_GONE };   /* ANSWERED: an automation's: done as asked; REFUSED: a question's: dismissed */
enum { YC_ANSWER_REPLY, YC_ANSWER_DISMISS, YC_ANSWER_ACCEPT, YC_ANSWER_REFUSE };
enum { YC_BOTRUN_RUNNING, YC_BOTRUN_DONE, YC_BOTRUN_FAILED, YC_BOTRUN_MISSED, YC_BOTRUN_SKIPPED, YC_BOTRUN_UNKNOWN, YC_BOTRUN_LIMITED,
       YC_BOTRUN_INTERRUPTED,     /* J50: cut off when the app went, not gone on with (its bot's "go on after a restart" off) */
       YC_BOTRUN_CAPPED,          /* BT4: reached its turns, minutes or tokens: stopped, its workers with it */
       YC_BOTRUN_UNCHANGED };     /* BT6: its check said the same as last time: nobody woken (one row, its time moved on) */
#define YC_AUTO_FAILS 3           /* BT4: an automation's failures in a row: it stops itself, and is among what waits for its owner */

/* CMD_QUEUE's ops. CMD_PROMPT while a turn runs queues the message, or (i1 1) steers it into the turn when
 * the agent can (Claude Code, Codex; not a "/" command), queued when it cannot */
enum { YC_AUTH_UNKNOWN = 0, YC_AUTH_CHECKING, YC_AUTH_OUT, YC_AUTH_IN, YC_AUTH_WAITING, YC_AUTH_ERROR };   /* EV_AGENT_AUTH's i1 */
enum { YC_QUEUE_REMOVE = 0, YC_QUEUE_EDIT, YC_QUEUE_SEND_NOW, YC_QUEUE_RESUME };
enum { YC_MARK_PIN = 0, YC_MARK_ARCHIVE, YC_MARK_SNOOZE, YC_MARK_UNREAD };   /* CMD_THREAD_MARK */
/* a worktree's state (EV_WORKTREE, the worktrees table): being made, there, could not be made (or was cancelled), its
 * folder gone, being deleted, deleted */
enum { YC_WT_NONE = 0, YC_WT_PREPARING, YC_WT_READY, YC_WT_FAILED, YC_WT_MISSING, YC_WT_DELETING, YC_WT_DELETED,
       YC_WT_SETUP_FAILED /* step 6: made, its setup failed (wait): the message waits; its error the output's end */ };
/* CMD_WORKTREE's i1 (RECREATE: its folder went, made again). Step 5: APPLY its work into the project's folder as
 * uncommitted changes (seq 1: its own uncommitted changes too), UPDATE it to its base (a merge), MERGE_ABORT that
 * merge left with conflicts. EV_WORKTREE i2: 1 a merge with conflicts in it */
enum { YC_WT_RETRY = 1, YC_WT_IN_PROJECT = 2, YC_WT_RECREATE = 3, YC_WT_APPLY = 4, YC_WT_UPDATE = 5, YC_WT_MERGE_ABORT = 6,
       YC_WT_SETUP_AGAIN = 7, YC_WT_SETUP_SKIP = 8 /* step 6: its setup run again; or the message goes without it */,
       YC_WT_ADOPT = 9 /* plan 25: one found is ycode's to clean up from now on (managed) */, YC_WT_DELETE = 10 /* ... deleted, its snapshot kept */,
       YC_WT_CANCEL = 11 /* ... being made: not after all */ };
enum { YC_TREE_TOOL = 1, YC_TREE_FOUND = 2, YC_TREE_ENTERED = 3 };   /* how a worktree came to be attached: made with ycode's tool; found
                                                                      * made by its agent; its agent went into one made elsewhere */
#define YC_TURN_TREE (-1)   /* RK_CHANGES', RK_DIFFFILE's and RK_WTSUMMARY's n: id is a registered worktree (EV_TREES' id) */
#define YC_DIFFIMAGE_SIDE 1400   /* two of them are at most what one RK_IMAGE may be (15.7 MB of pixels) */
enum { YC_DIFFIMAGE_NONE, YC_DIFFIMAGE_PICTURE, YC_DIFFIMAGE_WHY };   /* RK_DIFFIMAGE's kinds: there is no such file on that side; a picture; a text */
#define YC_TURN_FOLDER (-2)   /* RK_CHANGES' and RK_DIFFFILE's n: id is a row of RK_TURNFOLDERS: what that turn changed in that folder */
#define YC_QUEUE 16            /* messages a thread queues; past it, refused with a toast */
#define YC_STOP_GRACE 15.0     /* seconds a stop may take before the thread is called unresponsive (YCODE_STOP_GRACE in tests) */
/* An agent's usage limits as it last said (RK_AGENTOPTS "limits:<agent>", kept across runs): JSON [{name, used, resets}],
 * name "5h", "week" or another window's ("6h", "2d", Claude's own key), used percent, resets Unix seconds (0 not known).
 * A turn that hit one ends with an error item whose input is {"continue_at": unix} (or {"continue_at": 0} when it
 * was called off or done): at that time, if nothing was sent since, it goes on by itself */
#define YC_PASTE_ATTACH (8u << 10)   /* text pasted into a composer from this long goes as an attached file, not in the message */
#define YC_LIMIT_MARGIN 60     /* seconds after the reset before going on (YCODE_LIMIT_MARGIN in tests) */
/* An agent that can resume its session (Claude Code, Codex) is ended after this long idle with nothing waiting
 * (no request, no background task, no sub-agent, no queue); the next message starts it again on the same session
 * (Orca's agent hibernation). YCODE_HIBERNATE_SECONDS in tests */
#define YC_HIBERNATE_SECONDS 1800

#define YC_FETCH_MAX ((size_t)64 << 20)   /* a file sent to a remote window to open with its system app; a larger one is refused */
#define YC_ATTACH_MAX ((size_t)20 << 20)   /* a pasted picture's bytes; a larger one is refused (the clipboard read stops there too) */

#define YC_BG_TASKS 32      /* EV_SUMMARY's background tasks listed; past them, not */
#define YC_BG_WHAT 160      /* a background task's description, cut there */
#define YC_BG_ID 64         /* a background task's id as the core keeps it (its start, its end: yc_bg_state); a longer one
                             * compared by its first YC_BG_ID - 1 bytes */
#define YC_BG_ENDED 8       /* background tasks that just ended, kept to be shown how (EV_SUMMARY's "!" lines): past it the
                             * oldest is dropped */
#define YC_BG_LINGER_MS 8000   /* ... for this long after their end, then not listed (the UI fades them out over the last s) */
/* how a background task ended (EV_SUMMARY's "!" lines; yc_ev_bg_ended): not told (it left the agent's list), it ran to its
 * end, it failed, the agent killed it at its time limit, you stopped it, the agent stopped it (its own tool), killed
 * otherwise, gone with the agent's process (stopped, rewound, switched, quit, crashed) */
enum { YC_BG_END_LEFT, YC_BG_END_DONE, YC_BG_END_FAILED, YC_BG_END_TIMEOUT, YC_BG_END_STOPPED, YC_BG_END_AGENT, YC_BG_END_KILLED,
       YC_BG_END_GONE };
#define YC_DOCK_ASKS 5      /* EV_PROJECT_SUMMARY's threads stopped on an error, waiting, running, to review: this many of each listed; past them, counted only */
#define YC_DOCK_TITLE 80    /* ...their titles cut at this many bytes (whole characters) */
#define YC_SUBAGENTS 16     /* EV_SUMMARY's sub-agents of a turn; past them, not listed (their rows are still there) */
#define YC_ASK_DETAIL 400   /* EV_SUMMARY s3: the rest of a long command is cut (the thread has it whole). Questions, a server's request and a call of ycode's own tools: YC_ASK_QUESTIONS */
/* A request that asks questions (Claude's AskUserQuestion, Codex's request_user_input): its detail is
 *   {"ycode.questions":[{"id","header","question","multi":bool,"other":bool,"secret":bool,"options":[{"label","description"}]}]}
 * (core/state.c yc_ev_question), the same for every driver; the UI draws it as a form (ui/views/question.c). Its answer is
 * the option "answers:" and a JSON object, each question's id to its answers (strings: the labels chosen, or what was typed),
 * or "answer:" and one label (the first question's, from the thread list's row), or YC_QUESTION_SKIP */
#define YC_QUESTIONS_KEY "ycode.questions"
/* plan 22 (servers.md SV7): a request of the core's own, before an agent does something on a server: its text is {this: {server,
 * login, tag (YC_SRV_TAG_*), kind (YC_SRVLOG_EXEC, _INPUT), command (whole; what cannot be seen written out), cwd, why (the
 * agent's words), sudo; an input's: into (the command it goes to), eof; a file's (_UPLOAD, _DOWNLOAD): local, remote, size,
 * over (it replaces one; command: the two paths)}}; in EV_SUMMARY's s3 whole (YC_ASK_QUESTIONS at most).
 * Never answered by YCode for the person */
#define YC_SRV_ASK_KEY "ycode.server"
#define YC_QUESTIONS 8            /* questions in one request; the rest dropped */
#define YC_QUESTION_OPTIONS 16    /* a question's options; the rest dropped */
#define YC_ASK_QUESTIONS 32768    /* EV_SUMMARY s3 of a request with questions: the form whole (descriptions dropped, then the last
                                   * questions, to fit; each text is cut first: question 1000 bytes, label 160, description 400) */
#define YC_QUESTION_SKIP "deny"   /* the option that answers none of them (the agent is told the person declined) */
#define YC_ANSWER_TEXT 4096       /* a typed answer, bytes */

/* item kinds */
/* item kinds (IT_STEER: a message steered into a running turn, shown as the user's but no turn of its own);
 * a user item's status is how long its turn worked, in seconds (0 not known or not over); a
 * compaction's (the agent made its context smaller) is a tool status, running while it compacts, its text
 * "trigger \t tokens before \t tokens after" (trigger "manual" or "auto", 0 not known) */
enum { YC_REVERT_NATIVE = 1, YC_REVERT_FRESH = 2 };   /* EV_CHECKPOINTS i2: the agent rewinds itself (after i3); a new session (G28) */
enum { IT_USER = 1, IT_TEXT, IT_THOUGHT, IT_TOOL, IT_PLAN, IT_PERMISSION, IT_ERROR, IT_INFO, IT_COMPACT, IT_STEER };
/* tool and plan step status, same order as cui_task_status */
enum { TS_PENDING = 0, TS_RUNNING, TS_DONE, TS_FAILED, TS_SKIPPED };
/* file kinds (RK_FILE) */
enum { FILE_TEXT = 0, FILE_BINARY, FILE_IMAGE, FILE_LARGE };   /* FILE_LARGE: text over 1 MB, read by line */
/* thread status */
enum { TH_IDLE = 0, TH_STARTING, TH_RUNNING, TH_ERROR };

/* plan 26 step 2: the lines of a project's intro, and their bytes (past them cut, at a character); CMD_INTRO's i1 */
enum { YC_INTRO_WHAT, YC_INTRO_PARTS, YC_INTRO_OFFERS, YC_INTRO_NEEDS, YC_INTRO_RUN, YC_INTRO_NOT, YC_INTRO_LINES };
#define YC_INTRO_WHAT_MAX 240      /* the one shown in lists of projects */
#define YC_INTRO_LINE_MAX 900      /* the others */
enum { YC_INTRO_SAY, YC_INTRO_GIVE_BACK, YC_INTRO_WRITE, YC_INTRO_STOP };

/* plan 26 step 3: CMD_GROUP's i1; EV_GROUP_DONE's i1: a name that is none (CMD_SPACE's rule, but two may have the same), more groups or
 * members than may be, no member, its folder not made (s1), gone. Its name: YC_SPACE_NAME characters at most */
enum { YC_GROUP_NEW = 0, YC_GROUP_SET };
enum { YC_GROUP_OK = 0, YC_GROUP_BAD_NAME, YC_GROUP_FULL, YC_GROUP_MANY, YC_GROUP_NONE, YC_GROUP_FAILED, YC_GROUP_GONE };
#define YC_DRAFT_GROUP (-1)        /* RK_AGENTOPTS' n: a draft in a project group */
#define YC_GROUPS_MAX 64           /* past it a new one is refused */
#define YC_GROUP_MEMBERS 32        /* past them the list is refused: a main conversation is told of each */

/* plan 30 (docs/design/lead/worklist.md WL1, WL3): a project's list of work, kept by its main conversation. An item's state (kept in its
 * row: added to at the end only), whose idea it is, its flags, how far the list goes by itself */
enum { YC_WORK_IDEA = 0 /* an agent's, nobody agreed to it yet */, YC_WORK_QUEUED, YC_WORK_DOING, YC_WORK_CHECK, YC_WORK_BACK /* done by its own
       account, to be judged */, YC_WORK_DONE /* passed, not in the main branch yet */, YC_WORK_STUCK, YC_WORK_MERGED, YC_WORK_DROPPED, YC_WORK_UNDONE,
       YC_WORK_STATES };
#define yc_work_over(state) ((state) >= YC_WORK_MERGED)
enum { YC_WORK_SAID = 0 /* the person's words ask for it */, YC_WORK_ADDED /* an agent's idea */, YC_WORK_AGREED /* that, and the person's yes to it */,
       YC_WORK_HANDED /* a conversation of the person's, handed over in the middle of it */ };
enum { YC_WORKF_LOOK = 1 /* only the person can say that it is right */, YC_WORKF_SEEN = 2 /* they looked */, YC_WORKF_LATER = 4 /* put off by them */,
       YC_WORKF_TAKEN = 8 /* its conversation is theirs now */, YC_WORKF_GO = 16 /* by hand: told to start */, YC_WORKF_HALT = 32 /* they stopped it */,
       YC_WORKF_EMPTY = 64 /* back with nothing changed: nothing to merge */, YC_WORKF_TELL = 128 /* handed over: the one that does it is not told so yet */,
       YC_WORKF_LOOSE = 256 /* back with files changed and nothing committed: nothing could be merged, so it cannot pass */,
       YC_WORKF_URGED = 512 /* its turn ended so, and ycode told the one who does it to commit (once): what they wrote until then is in its report */,
       YC_WORKF_NUDGED = 1024 /* it is the main conversation's to decide, and that said nothing of it for long: it was told so once more */,
       YC_WORKF_SILENT = 2048 /* ... nor did it then, or it reads nothing: the person's to decide now (it still may, too) */,
       YC_WORKF_WAITS = 4096 /* with HALT: handed over, and they had told it there to wait, or to show a plan first: it begins when they say so (READY). With
       LATER besides: they said not yet. TAKEN meanwhile: without HALT */,
       YC_WORKF_GOAHEAD = 8192 /* handed over: they said since that it begins, whatever they had said there of waiting */,
       YC_WORKF_LAND = 16384 /* it is to be merged into the main branch: the person said so, or the list merges by itself. Until it is in, whatever comes between; not once they say more of it */,
       YC_WORKF_CATCH = 32768 /* being done, with LAND: the main branch had moved and was brought into its worktree, and its conversation is asked whether it still holds */ };
/* why one that is to be merged was not (yc_work.land): a conversation is at work in the project's folder; that is at another branch than the item was begun from; files of the
 * person's that are not committed are in the way; the folder is at no branch or in the middle of a merge, or the item's worktree is gone; the main branch moves faster than it is
 * brought in; git's own words. BUSY goes on by itself, BRANCH, DIRTY and STATE once that is over, the others when it is asked for again */
enum { YC_LAND_BUSY = 1, YC_LAND_BRANCH, YC_LAND_DIRTY, YC_LAND_STATE, YC_LAND_MOVING, YC_LAND_FAILED };
enum { YC_LEAD_HAND = 0 /* what they start; so is every list without a main conversation, whatever its mode */, YC_LEAD_AUTO /* what they asked for, by itself */, YC_LEAD_FULL };
/* a list that goes by itself and starts nothing new for now: the person stopped it; or it did, YC_LEAD_ROW items in a row being held up: until one that was
 * begun comes back, or the person says so. What is being done is finished */
enum { YC_LEAD_GOES = 0, YC_LEAD_PAUSED, YC_LEAD_BROKEN };
#define YC_LEAD_ROW 3
/* EV_LEAD's base: YC_LEAD_PAUSED or _BROKEN in the lowest bits; nobody but the person can have anything of it go on; and, from YC_LEADF_ASKED on, how many of
 * those that wait for the person (i3) wait in their conversation, at a permission or a question: that conversation counts them too */
enum { YC_LEADF_PAUSE = 3, YC_LEADF_RESTS = 4 };
#define YC_LEADF_ASKED 8
enum { YC_LEADCMD_KEEPER = 0, YC_LEADCMD_SET, YC_LEADCMD_MODE, YC_LEADCMD_PAUSE };
enum { YC_WORKCMD_SET = 0, YC_WORKCMD_YES /* an idea: wanted */, YC_WORKCMD_LATER, YC_WORKCMD_READY /* put off; not any more (one that WAITS too: it begins) */, YC_WORKCMD_LOOKED,
       YC_WORKCMD_SAY, YC_WORKCMD_AGREE, YC_WORKCMD_MERGED /* it is in the main branch already, however it came there */, YC_WORKCMD_HAND,
       YC_WORKCMD_LAND /* to be merged; i2 1: now, whoever works in the project's folder and whichever branch that is at */ };
/* EV_LEAD_DONE: not to an item, or a conversation, as it is now; no such item, project, conversation (HAND: or nobody keeps the list); the list is full;
 * what was asked cannot be read; no such agent or role; that conversation cannot keep a list, or be an item of it (sent out by another, a bot's, its agent
 * takes no tools of ycode's; HAND: one that keeps a list, a sub-agent's, one of another project). HAND, of one that worked in the project's folder: files
 * its agent wrote are not committed, and would be left behind; files that changed while it was at work are not, which may be its doing or another's. HAND:
 * the last they said there of it was to wait with it, or to show a plan first: does it begin now? */
enum { YC_LEADNO_OK = 0, YC_LEADNO_NOW, YC_LEADNO_GONE, YC_LEADNO_FULL, YC_LEADNO_BAD, YC_LEADNO_WHO, YC_LEADNO_KEEPER, YC_LEADNO_DIRTY, YC_LEADNO_MAYBE, YC_LEADNO_HELD };
enum { YC_HAND_SURE = 1 /* though the answer was MAYBE */, YC_HAND_NOW = 2 /* it was HELD: begin now */, YC_HAND_LATER = 4 /* ... or not yet: it waits for their word */ };   /* HAND's i2, added up */
#define YC_LEAD_UNSAVED 20          /* of those files, named; the others are counted */
#define YC_LEAD_TOGETHER 32         /* items of a list done at once, at most (as many as agents.startedAtOnce lets be) */
#define YC_LEAD_TOGETHER_NEW 3      /* ... a new list's */
#define YC_LEAD_PAGE 50             /* rows of a page of RK_LEADDONE, RK_LEADLOG */
#define YC_LEAD_MOST (64u << 10)    /* RK_LEAD's bytes: past them the reports are left out, then the last items */
/* What happened to an item, kept (work_log: when, whose doing, `n` and a text besides; "" none): RK_LEADLOG, RK_WORK. A number is added
 * at the end only. TURN and WAITED are for the numbers alone, not shown */
enum { YC_WL_ADDED = 1 /* n: YC_WORK_SAID ... */, YC_WL_YES /* an agent's idea agreed to */, YC_WL_LATER, YC_WL_READY /* put off (text: as it was handed over, what they had said there); not any more */, YC_WL_GO /* told
       to start */, YC_WL_STARTED /* n: the conversation that does it */, YC_WL_BACK /* n: tokens it took */, YC_WL_STUCK /* n the same, text why */, YC_WL_STOPPED /* n
       the same */, YC_WL_AGAIN /* from the start, with another conversation */, YC_WL_PASSED /* text what to keep in mind */, YC_WL_RETURNED /* text what is wrong */,
       YC_WL_LOOKED, YC_WL_MERGED, YC_WL_DROPPED /* text why */, YC_WL_UNDONE, YC_WL_DECIDED /* for the person: text JSON {what, why, undo} */, YC_WL_CHANGED,
       YC_WL_TAKEN, YC_WL_GIVEN /* its conversation the person's; the program's again */, YC_WL_SPOKE /* the person, to its conversation itself */, YC_WL_AGREED /* text
       the command they agreed to */, YC_WL_KEEPER /* n: the main conversation now, 0 none */, YC_WL_MODE /* n: YC_LEAD_* */, YC_WL_TURN /* a turn of the main
       conversation, n its tokens; the person's doing when they spoke */, YC_WL_WAITED /* it went no further without the person: n seconds */,
       YC_WL_HANDED /* n: the conversation handed over */, YC_WL_URGED /* n: tokens it took; nothing of it was committed, and it was told to */,
       YC_WL_NUDGED, YC_WL_SILENT /* the main conversation said nothing of it: told once more; the person's to decide */,
       YC_WL_HELD /* handed over, and its conversation says that they had told it to wait: text what for; n tokens it took */,
       YC_WL_PAUSE /* the list itself: n YC_LEAD_GOES ... */, YC_WL_MORE /* it was finished, and the person had more to say of it: it goes on */,
       YC_WL_BROUGHT /* to be merged, and the main branch had moved: brought into its worktree, n commits; text: how many files are in conflict, "" none */,
       YC_WL_HOLDS /* ... and whoever did it says that it still holds: n tokens it took */, YC_WLS };
#define yc_wl_shown(kind) ((kind) != YC_WL_TURN && (kind) != YC_WL_WAITED)
#define yc_wl_spent(kind) ((kind) == YC_WL_BACK || (kind) == YC_WL_STUCK || (kind) == YC_WL_STOPPED || (kind) == YC_WL_TURN || (kind) == YC_WL_URGED || (kind) == YC_WL_HELD || (kind) == YC_WL_HOLDS)   /* its n are tokens */
enum { YC_BY_APP = 0, YC_BY_LEAD /* the main conversation */, YC_BY_PERSON, YC_BY_WORKER /* the one that does it */, YC_BY_AGENT /* another conversation, a bot */ };
/* Whom an unfinished item waits for, and why (core/lead/pushrule.c yc_work_waits: always one thing; what the person reads and what the
 * program goes by are the same answer). ITEM: another item, named beside it */
enum { YC_FOR_NOBODY = 0, YC_FOR_PERSON, YC_FOR_LEAD /* the main conversation */, YC_FOR_WORKER /* the one that does it */, YC_FOR_APP, YC_FOR_ITEM };
enum { YC_WAIT_NOTHING = 0, YC_WAIT_TAKEN, YC_WAIT_PERMIT, YC_WAIT_STOPPED, YC_WAIT_YES, YC_WAIT_LATER, YC_WAIT_GONE /* what it waited for is not done after
       all */, YC_WAIT_AFTER, YC_WAIT_COMMAND /* one of the repository's, to be agreed to */, YC_WAIT_START, YC_WAIT_PILE /* enough to judge first */, YC_WAIT_ROOM,
       YC_WAIT_CLASH /* one being done changes the same */, YC_WAIT_NOW, YC_WAIT_TREE, YC_WAIT_LIMIT /* its account's: goes on by itself */, YC_WAIT_WORK,
       YC_WAIT_JUDGE, YC_WAIT_STUCK, YC_WAIT_LOOK, YC_WAIT_MERGE, YC_WAIT_HELD /* they had told its conversation to wait: YC_WORKF_WAITS */,
       YC_WAIT_PAUSE /* the list starts nothing new for now: YC_LEAD_PAUSED, _BROKEN */, YC_WAIT_NET /* its connection was lost: goes on by itself */,
       YC_WAIT_LAND /* being merged */, YC_WAIT_BUSY /* to be merged once the turn that runs in the project's folder is over */, YC_WAIT_UNMERGED /* it could not be: YC_LAND_* */,
       YC_WAIT_LANDS /* another one of its project is merged first */, YC_WAIT_CATCH /* YC_WORKF_CATCH */,
       YC_WAIT_CROWD /* a place among all the agents (agents.startedAtOnce): not begun, or its conversation waits */, YC_WAITS };

/* batch 23: CMD_SPACE's i1; EV_SPACE_DONE's i1. The names: characters of UTF-8, trimmed, no control ones, none twice (ASCII
 * case aside); past YC_SPACES_MAX a new one is refused */
enum { YC_SPACE_NEW = 0, YC_SPACE_RENAME, YC_SPACE_MOVE, YC_SPACE_SET, YC_SPACE_DISBAND };
enum { YC_SPACE_OK = 0, YC_SPACE_BAD_NAME, YC_SPACE_TAKEN, YC_SPACE_FULL, YC_SPACE_GONE };
#define YC_SPACES_MAX 64
#define YC_SPACE_NAME 40
#define YC_SPACE_IDS 1024          /* projects a CMD_SPACE names at most; past them the rest are left out */

/* MOVE: s2 the new path (as RENAME's, its folder may differ). COPY: s1 inside the folder, IMPORT: s1 an absolute path from
 * outside (dropped on the tree); both go into the folder s2 ("" the root) under a name not taken ("a 2.txt") */
enum { FILE_OP_NEW_FILE = 0, FILE_OP_NEW_DIR, FILE_OP_RENAME, FILE_OP_TRASH, FILE_OP_REVEAL, FILE_OP_MOVE, FILE_OP_COPY, FILE_OP_IMPORT,
       FILE_OP_PICTURE };   /* CMD_PICTURE's answer only, no CMD_FILE_OP */

/* ---- resources ---- */

#define YC_PROTO_VERSION 1   /* the newest protocol this build speaks (CMD_HELLO i1, EV_HELLO i1) */
/* capability bits (CMD_HELLO ver, EV_HELLO seq): what a connection may use beyond the plain frames; the core picks those
 * both have. COMPACT: proto/wire.c's compact frames (transport.md "帧的紧凑编码"), remote connections only */
enum { YC_CAP_COMPACT = 1, YC_CAP_ZSTD = 2, YC_CAP_UPLOAD = 4, YC_CAP_EARLY = 8, YC_CAP_TOOLS = 16 /* CMD_TOOLS */ };   /* EARLY: the choice in EV_CAPS first, not after the greeting */   /* UPLOAD: its large commands as CMD_UPLOAD on the bulk channel (libnpf) */   /* ZSTD: the core's frames to it compressed (proto/zc.h), after its hello */
#define YC_CAPS ((uint64_t)(YC_CAP_COMPACT | YC_CAP_ZSTD | YC_CAP_UPLOAD | YC_CAP_EARLY | YC_CAP_TOOLS))
#define YC_UPLOADS 16                      /* uploads a connection holds not yet claimed; past them the oldest goes */
#define YC_UPLOAD_BYTES ((size_t)160 << 20)   /* their bytes; past them the oldest go */
#define YC_UPLOAD_WAIT 60                  /* seconds a command waits with no bytes of its upload coming: then it fails, said */
#define YC_UPLOAD_HELD ((size_t)32 << 20)    /* a waiting connection's later frames kept meanwhile; past them it is closed */   /* this build's */
enum { YC_ENV_SET = 1, YC_ENV_DELETE, YC_ENV_SEEN, YC_ENV_PLATFORM, YC_ENV_CACHE, YC_ENV_CACHE_GET, YC_ENV_BACKUP, YC_ENV_BACKUPS_GET, YC_ENV_PLATFORM_DELETE, YC_ENV_HOSTBUILD };   /* PLATFORM_DELETE: s1 a kept platform's id, forgotten (refused while an environment is on it) */   /* CACHE: s1 its id, blob its display
                                                                                                    * cache (frames; empty: cleared); CACHE_GET: EV_ENV_CACHE; BACKUP: s1 its id, s2 the folder there,
                                                                                                    * s3 the file in it, blob the unsaved text, i2 its base hash (i3 1: removed): this computer's copy of
                                                                                                    * a backup the window sent that environment; BACKUPS_GET s1: each as EV_ENV_BACKUP */
/* CMD_ENV HOSTBUILD (docs/remote.md "主机的构建"): s1 a machine ("linux-x64"), the host build of this version for it, from this
 * version's release (its SHA256SUMS signed by the update key), kept under <data>/hostbuilds/<version>/; i2 1: the download
 * given up by this window. EV_HOSTBUILD */
enum { YC_HOSTBUILD_CHECKING = 1, YC_HOSTBUILD_DOWNLOADING, YC_HOSTBUILD_READY, YC_HOSTBUILD_FAILED };
#define YC_ENV_BACKUPS 64   /* an environment's backups this computer keeps a copy of; past them a new one is not kept (the remote's is) */
#define YC_ENV_CACHE_MAX (64u << 20)   /* an environment's display cache, bytes: a larger one is not kept */   /* CMD_ENV's ops (PLATFORM: s1 a platform's config or link, kept) */
#define YC_PLATFORMS 8   /* platforms a device keeps (remote/platforms/<id>.json); one more replaces the one used longest ago */
enum { YC_DEVICE_SCOPE = 1, YC_DEVICE_REVOKE, YC_DEVICE_FORGET };   /* CMD_DEVICE's ops */
enum { YC_DESK_ALLOW = 0, YC_DESK_DROP, YC_DESK_INSTALL, YC_DESK_UNINSTALL };   /* CMD_DESK's i1 (INSTALL, UNINSTALL: Windows' service, elevated) */
#define YC_DESK_SERVICE "ycode-desk"              /* plan 19 D6: the remote desktop's Windows service */
#define YC_DESK_GRANTS_PIPE "ycode-desk-grants"   /* its session process's pipe for the core's grants (Windows: the named pipe of it) */
/* ... and its pipe for the platform's "yremote" config (the core fetched it; the service's folder is not the person's to
 * write): u32 little endian its bytes (at most YC_PLATFORM_MAX), then them; answered with one byte. Checked there again
 * as any outside input (desk/platcfg.h). TAKEN: written, in use once the service starts again (the core asks "rekey") */
#define YC_DESK_PLATFORM_PIPE "ycode-desk-platform"
enum { YC_DESK_PF_SAME = 'S', YC_DESK_PF_TAKEN = 'T', YC_DESK_PF_REFUSED = 'R', YC_DESK_PF_FAILED = 'E' };   /* REFUSED: not one, or not an administrator's; FAILED: not written */
#define YC_ROOT_HOME (-1)   /* plan 19: a terminal's root that is the core's user's home folder (the remote desktop's page): no project's */
/* plan 22 (docs/design/remote/servers.md): CMD_SRV's i1, and a server's fields */
enum { YC_SRV_SET = 1, YC_SRV_DELETE, YC_SRV_IMPORT, YC_SRV_TEST, YC_SRV_STOP, YC_SRV_FORGET };
enum { YC_SRV_LINK_BEGIN = 1, YC_SRV_LINK_IN, YC_SRV_LINK_END };   /* CMD_SRV_LINK's i1 */
enum { YC_SRVF_UPLOAD = 1, YC_SRVF_DOWNLOAD, YC_SRVF_MKDIR, YC_SRVF_RENAME, YC_SRVF_REMOVE, YC_SRVF_STOP, YC_SRVF_CLEAR };   /* CMD_SRV_FILE's i1 */
enum { YC_SRVX_WAITING = 0, YC_SRVX_RUNNING, YC_SRVX_DONE, YC_SRVX_FAILED, YC_SRVX_STOPPED };   /* RK_SRVXFERS' state */
enum { YC_SRV_AUTH_AUTO = 0, YC_SRV_AUTH_PASSWORD, YC_SRV_AUTH_KEY, YC_SRV_AUTHS };
enum { YC_SRV_TAG_NONE = 0, YC_SRV_TAG_TEST, YC_SRV_TAG_PRODUCTION, YC_SRV_TAGS };
enum { YC_SRV_LEVEL_OFF = 0, YC_SRV_LEVEL_ASK, YC_SRV_LEVEL_READ, YC_SRV_LEVEL_ALL, YC_SRV_LEVELS };   /* what agents may do on it (SV7) */
enum { YC_SRV_OWN_TELL = 0, YC_SRV_OWN_REFUSE, YC_SRV_OWNS };   /* an agent's own `ssh` to it (SV11) */
enum { YC_SRV_TEST_NONE = 0, YC_SRV_TEST_CONNECTING, YC_SRV_TEST_OK, YC_SRV_TEST_FAILED };
/* RK_SRVLOG's kind, status, by */
enum { YC_SRVLOG_TEST = 1, YC_SRVLOG_EXEC, YC_SRVLOG_INPUT, YC_SRVLOG_UPLOAD, YC_SRVLOG_DOWNLOAD, YC_SRVLOG_LIST, YC_SRVLOG_TERMINAL, YC_SRVLOG_FILE, YC_SRVLOG_LINK };   /* LINK: a remote environment's connection */
enum { YC_SRVLOG_RUNNING = 0, YC_SRVLOG_DONE, YC_SRVLOG_FAILED, YC_SRVLOG_STOPPED, YC_SRVLOG_REFUSED, YC_SRVLOG_UNKNOWN, YC_SRVLOG_STATES };
enum { YC_SRVLOG_BY_PERSON = 1, YC_SRVLOG_BY_READONLY, YC_SRVLOG_BY_RULE, YC_SRVLOG_BY_LEVEL, YC_SRVLOG_BY_NOBODY };
#define YC_SRVLOG_PAGE 50
enum { YC_REMOTE_APPLY = 0, YC_REMOTE_ENABLE, YC_REMOTE_DISABLE, YC_REMOTE_KEY, YC_REMOTE_SHARE, YC_REMOTE_PLATFORM, YC_REMOTE_CLAIM, YC_REMOTE_LINK, YC_REMOTE_PROBE, YC_REMOTE_RELAY, YC_REMOTE_FETCH };   /* FETCH: s1 a platform's address, its config fetched and compared (EV_REMOTE_KEY i1 4; core/remote/platfetch.c) */   /* RELAY: s1 the account's relay node choice ("" automatic; the helper, the platform) */   /* PROBE: the relay nodes measured again (the helper; RK_REMOTE "nodes") */   /* CLAIM: s1 a claim code (this host to the account that made it); LINK: the same by the browser (EV_REMOTE_KEY i1 2 the page and its code, i1 3 over) */   /* SHARE: a share code (s1 its label); PLATFORM: s1 a platform's config, this host on it (NULL: none) */   /* CMD_REMOTE's i1 (ENABLE i2 a port, 0 the one set) */
#define YC_DEVICES 256   /* devices remembered; past it the one seen longest ago goes */
#define YC_BROWSE_MAX 2000    /* RK_BROWSE's folders listed; past them counted */
#define YC_ENVS 64           /* environments known at most (remote.md); one more is refused (a toast) */
#define YC_NOTIFY_RECENT 300.0   /* seconds: a remote client the person used within this posts the notifications (EV_NOTIFIER) */
#define YC_PROTO_MIN 1       /* the oldest it still speaks: a client's [lowest, newest] must meet [YC_PROTO_MIN, YC_PROTO_VERSION] */

/* api-client.md AP2: what "test direct" found for an endpoint (RK_AGENTS' "direct") */
enum { YC_DIRECT_UNTESTED, YC_DIRECT_TESTING, YC_DIRECT_OK, YC_DIRECT_REFUSED };

/* what a key names; id, n and path as each says */
enum {
    RK_NONE = 0,
    RK_AGENTS,         /* the agent catalog: JSON [{id,name,available,detail}] */
    RK_BRANCHES,       /* id a root: "l|r|t \t name \t *?" a line each (gitops.h yc_git_branches); empty: not a repository */
    RK_REPOS,          /* id a root: the repositories inside it, a line each, "--\n", its worktrees (gitops.h yc_git_repos, yc_git_worktrees) */
    RK_ITEMS,          /* id a thread: its index (proto/items.h: an entry per item, no text; ver the items' version), then EV_ITEM /
                          EV_APPEND / EV_TRUNCATE as they change. RES_SAME: the version the UI holds is current */
    RK_PAGE,           /* id a thread, n a page: the content of its items n*YC_PAGE_ITEMS on (proto/items.h), long outputs cut */
    RK_TOOLOUT,        /* id a thread, n an item's seq: its tool output whole (the item's EV_ITEM has it cut) */
    RK_RUNCONFIGS,     /* id a root: "d" or "f" (recognized, or .ycode/run.json) \n, the file's problems \x1e, then a configuration a
                          line: name \t command line \t cwd \t env (NAME=value, \x1f between) (runconfig.h) */
    RK_DIR,            /* id a root, path a folder ("" the root): its entries, folders first, a line each: "d" or "f", a symbolic link "l" (to a folder), "k" (to a file), "b" (its target not there),
                        * capitals when git ignores it, \t, the name */
    RK_FILE,           /* id a root, path a file: "kind (FILE_*) \t size \t mtime (ns) \t inode" and a newline, then FILE_TEXT's text
                          (up to 1 MB), FILE_IMAGE's whole path; nothing for the others. A new version is a change on disk.
                          RES_ERROR: it is not there, or not a file. The editor takes the text (ui_res_take) */
    RK_BACKUP,         /* id a root, path a file: the editor's unsaved edits backed up for it (core/fs/backup.c), empty none */
    RK_MARKS,          /* id a root, path a file: its lines changed since HEAD, a line each: first \t last \t color (0 changed, 3 added),
                          lines from 0; empty when unchanged, untracked, or over 1 MB */
    RK_GITSTATUS,      /* id a root: its git letters, a line each: letter \t path (D U A R M !; gitops.h) */
    RK_AGENTCHG,       /* id a thread: while its agent works, the paths it changed this turn, a line each; empty otherwise */
    RK_CHANGES,        /* n a turn and id its thread, or n 0 and id a root (the working tree against HEAD: the folder's): its changed files, a line each:
                          status \t added \t removed \t staged (1: the staging area differs) \t path. RES_ERROR: not a repository.
                          n YC_TURN_TREE, id a worktree: all it changed since it began (its start commit against its files, committed or not) */
    RK_DIFFFILE,       /* id and n as RK_CHANGES', path a file: "old \t new \t staged" lengths (-1: none), a newline, the three texts each ended by a NUL */
    RK_FILEINDEX,      /* id a root: every file git lists (tracked, and untracked not ignored), a path a line, as git sorts them;
                          empty: not a repository. Used by quick open and @ mentions while they are open */
    RK_SEARCH,         /* id a root, n YC_SEARCH_* flags, path "include \x1f exclude \x1f navigation \x1f query" (yb_search_spec):
                          the hits in batches as they are found, RES_SNAP then RES_DELTAs, each line "path \t line \t col \t len \t at \t text"
                          (core/fs/search.c); the last batch ends with the line "\tdone". A new query is a new key: letting go of
                          the old one stops its search */
    RK_AGENTOPTS,      /* path "agent" or "agent \t model", id a thread or 0 (a draft; n the bot whose home it is in, YC_DRAFT_GROUP in a project group): the options worked out for it (JSON, as
                          EV_CONFIG's) from the agent's catalog (probed or reported), the thread's choices and the person's last
                          picks (catalog.c): what a draft, an old thread or a switch not made yet shows. "pick:" the person's last
                          agent; "cmds:<agent>", "limits:<agent>" what its sessions reported (agents.c) */
    RK_IMPORTS,        /* the sessions Claude Code and Codex kept themselves (core/agent/import_scan.c), newest first, a line each:
                          agent \t session \t mtime (Unix s) \t folder \t title \t file \t thread (imported as, 0 not) */
    RK_IMAGE,          /* id a root, n the longest side wanted (pixels), path a picture (PNG, JPEG): "w \t h \t width \t height" (as
                          sent, scaled down to n; as in the file) and a newline, then RGBA8, w*h*4 bytes (core/fs/files.c, decoded with
                          media/image.c). A new version is a change on disk. RES_ERROR: not there, not a picture shown, too large */
    RK_PERMS,          /* the system's permissions for what the core and its programs touch (os/perms.h), a line each: "system \t mac|windows|linux",
                          "owner \t app" (whose they are when not ycode's; empty: ycode's), "full \t state" (Full Disk Access, YC_PERM_*) */
    RK_WTSUMMARY,      /* id a thread: what deleting its worktree would take (core/git/worktree.c), a line each: "deletable \t 0|1"
                          (1: ycode made it and no other thread uses it), "changed \t N" (uncommitted files: in the snapshot),
                          "ahead \t M" (commits past where it started: the branch stays), "ignored \t K \t bytes" (not in the snapshot:
                          gone with it), then up to 5 of those paths. n YC_TURN_TREE: id an attached worktree instead */
    RK_PROBLEMS,       /* id a root, path a file: its problems on disk (core/fs/checkers.c: ycode's checks and an installed checker),
                          a line each: "line \t col \t len \t level \t rule \t source \t text" (syntax/lint.h's; 0-based), by line */
    RK_THREADSEARCH,   /* path a query (3 characters at least), id a thread (its matches, in order: the conversation's find bar) or 0
                          (every thread's, best first, 3 each: the thread list's search); a line each: "thread \t seq \t snippet" (F3) */
    RK_BOT,            /* (before batch 21: RK_BOT_HOME has it all; not computed) id a bot: JSON {automations: [{id, name, prompt, schedule, grace, enabled, next, precheck, last_status,
                          last_at}], runs: [{id, automation, name, thread, due, started, ended, status (YC_RUN_*), note}]} (newest 50) */
    RK_BGOUT,          /* id a thread, path a background task's id: the end of its output file (YC_BGOUT_TAIL bytes), as its agent
                          named it (F5; Claude Code's background shells) */
    RK_LOG, RK_COMMIT, RK_CONFLICTS,   /* F7, below */
    RK_MCP,            /* batch 8 step 5: id the root: {library: [...] (values masked), claude: [...], repo: [...], project} */
    RK_SKILLS,         /* batch 8 step 4: id the root (0 none): {skills: [{name, description, path, dirs, agents, link, target}], more} */
    RK_ROLES,          /* batch 8: roles.json's shape {roles: [...], agents: {id: {skill, callable}}} (core/agent/roles.c) */
    RK_STORAGE,        /* worktree step 6: JSON {worktrees: [...], loose: [paths], root} (core/git/storage.c) */
    RK_DIRSIZE,        /* path a folder under the worktrees' root: "bytes \t files \t cut" */
    RK_NETIMAGE,       /* F10: path an https URL, n the longest side wanted: as RK_IMAGE (fetched by curl, 10 MB) */
    RK_WTCAN,          /* worktree step 3: id a root: "" a worktree can be made from it, else why not (a message id: a linked worktree,
                          a bare repository, no commit yet, git older than 2.17) */
    RK_STASHES,        /* F7's stash: id a root: "stash@{N} \t time \t message" a line (YC_STASH_MAX at most); RK_COMMIT shows one */
    RK_THEMES,         /* S6: <data>/themes' files, "name \t length \n bytes" each (length -1: too large, no bytes); "more \t N \n" past 30 */
    RK_BOT_ACTIVITY,   /* (before batch 21: RK_BOT_HOME; not computed) id a bot (its home): JSON [{at, kind (0 an automation's run, 1 a memory change, 2 work sent out), title, status
                          (YC_BOTRUN_*, YC_MEMBY_*), thread, added, removed}], newest first, at most 100 (docs/design/bot/page.md) */
    RK_BOT_CHANNELS,   /* id a bot: JSON {kinds: [{id, name, note, person, fields [{key, label, hint, kind (text, secret, switch), required}]}] (the
                          channels there are), channels: [{id, kind, state (YC_CH_*), enabled, complete, fields {key: its text, or a bool (a secret: set)}, owner, members [ids], pending {id, name}
                          (the first to write privately with no owner yet: to confirm), requests [{id, name, at}], events, sent}]} (bot/chanhost.c) */
    RK_BOT_MEMORY,     /* id a bot (its home): JSON {facts: [{line, text, kind, owner, marked, from}], more, tidy, tidying, pending: [{id, at, label, line, text, kind}],
                          history: [{id, at, by (YC_MEMBY_*), label, thread, added, removed (lines), undone}]} (the newest 50) */
    RK_ATTACHIMAGE,    /* path a picture attached to a message (absolute: pasted into the data folder, or chosen anywhere), n the longest
                          side wanted: as RK_IMAGE (the composer's preview of an attachment) */
    RK_BLAME,          /* id a root, path a file: who changed each line last (git blame of the file on disk; core/git/history.c):
                          "c \t oid \t time (Unix s) \t author \t summary" a commit each (an oid of zeros: not committed),
                          then "r \t first line (from 0) \t count \t commit (its c line's index)" a run each; "" none (not
                          tracked, not a repository, too large) */
    RK_SHELLS,         /* the shells installed (os/pty.h yb_pty_shells): a full path a line, the default first */
    RK_STATS,          /* V3 (resource-layer.md): the core's measures, computed when subscribed (in memory), a line each:
                          "lane \t name \t running \t waiting \t tasks \t wait p50 \t p95 \t max \t run p50 \t p95 \t max" (ms),
                          "first \t answers \t p50 \t p95 \t max" (a subscription to its first answer), "keys \t n", "chain \t reports
                          held (J58) \t asks \t answered (J57) \t made to wait for room (G46) \t agents at work now",
                          "syntaxes \t sets built \t languages from files \t files failed \t sets retired \t sets made to wait" (Y5),
                          "usage \t state \t files \t rounds \t batches \t records \t duplicates \t replays \t long lines skipped \t
                          rewritten \t refused \t failures \t the last round (ms)", "quota \t asked \t failed \t profiles kept" (batch 13),
                          "textjob \t started \t done \t failed \t cancelled \t refused \t running \t of them direct \t waiting \t
                          waiting at most", "seltr \t started \t done \t failed \t cancelled \t from the cache \t refused \t evicted \t
                          entries \t bytes" (translation-select.md), "owncall \t calls of ycode's own tools \t put on their row \t of them
                          on one that came after \t let go, no row found \t waiting for one" (plan 25 OT3). Its path "kind \t id \t n \t path"
                          (a key; tests): "key \t computations" of that key alone (the "kept" line's count is every key's) */
    RK_SYNTAXES,       /* Y4: <data>/syntaxes' files, as RK_THEMES ("name \t length \n bytes" each, length -1: too large; "more \t N \n"
                          past YB_SYN_FILES); the UI builds its language set from them (syntax/langfile.c) */
    RK_USAGE,          /* batch 13 (docs/design/product/usage.md Q6; core/usage/uquery.c has the path's parts and the answer):
                          path "range=week;back=0;group=model;f.src=claude", the agents' usage summed: totals, the range before,
                          a series by bucket and group, a ranking; JSON */
    RK_USAGE_HEAT,     /* batch 13: path "metric=tokens|cost|req;days=371", a value a local day (the calendar's heat map); JSON */
    RK_QUOTA,          /* batch 13 (usage.md Q9; core/usage/quota.c): path a profile's id: its plan's windows and its balance, JSON
                          {kind, source (api, session, none), plan, windows [{name, used_pct, used, limit, unit, resets}],
                          balance [{amount, currency, kind}], expires, at, stale, error {kind (auth, transient, unsupported,
                          need_cred, shape), text}}; {"source": "none"} when it has no way to tell */
    RK_PROJECT_ICON,   /* batch 14 D6: id a project, n the longest side wanted: its picture, as RK_IMAGE's: the person's (CMD_PROJECT_ICON),
                          else .ycode/icon.png in its folder, else the first of a fixed list there (core/fs/files.c, PROJECT_ICONS);
                          RES_ERROR: none (its initials), or "-" chosen */
    RK_BGCMD,          /* id a thread, path a background task's id: its command whole as its agent started it (EV_SUMMARY's line has
                          the first YC_BG_WHAT bytes), at most YC_BG_CMD_MAX bytes (longer: cut, " …" after it); "" not known */
    RK_TRANSLATION,    /* id a thread, n an item's seq, path a language: its translation (translation.md TR4), JSON {state (none, waiting,
                          running, done, error), text, error (a message id or the CLI's words), cut (the reply too long: only its start
                          translated), agent, model}; while running each loop turn's pieces make a new version */
    RK_TRANSLATIONS,   /* id a thread, path a language: the replies with a kept translation, a seq a line (YC_TRANSLATED_SEQS at most, the
                          newest); invalidated as one is kept or removed */
    RK_UPDATE,         /* the in-app update (core/update/update.c): JSON {state (idle, checking, latest, available, downloading, ready,
                          failed), current, channel, how ("" this copy updates itself; else a command, or package, zip, source,
                          unknown), checked_at, error_id, error, version, date, summary {en, zh}, notes {en, zh}, size, critical, page} */
    RK_PROMPTS,        /* id a project: the person's messages in its conversations, newest first (core/state.c), for Up in the composer:
                          a record each, "thread \t text \x1e" (a \x1e inside the text made a space), YC_PROMPTS_MAX of them and
                          YC_PROMPT_BYTES of each at most (longer: left out), no text twice; invalidated as one is sent */
    RK_TEXT_TRANSLATION,   /* path yc_seltr_path's ("<language>:<hash>"): a selection's translation (translation-select.md SL3), in memory
                              only (core/agent/seltr.c), JSON as RK_TRANSLATION's; {"state": "none"} not asked (or gone from the cache) */
    RK_BROWSE,         /* batch 9 (remote.md "添加项目"): path an absolute folder on the core's machine ("" its home): its folders, for a
                          window that cannot show that machine's own folder picker: the folder itself (absolute, as the core resolved
                          it) on the first line, then each folder in it a line, sorted, hidden ones (a leading dot) after a "." line;
                          at most YC_BROWSE_MAX, then "m\t<how many more>". n 1: each folder with its modified time, and for
                          the home that machine's places (home, Desktop, Documents, Downloads, its volumes); n 2: the files too
                          (a file picker's, ui/views/filepick.c): proto/browse.h */
    RK_DEVICES,        /* batch 9 (remote.md "设备表"): the devices that came to this core remotely, JSON [{key, name, route ("ssh",
                          "npf"), scope (YC_SCOPE_*: what it may at most, 0 as it came), last_seen (Unix s), connected (now), revoked}] */
    RK_REMOTE,         /* batch 9: this machine as a remote host, JSON {enabled, port, host, running (its helper), why (given up on),
                          remote (remote clients now), platform: the helper's remote/host-status.json ({platform, name, number,
                          online, owner, error}) or null}; the direct key is never in it (CMD_REMOTE KEY, to this machine's windows) */
    RK_FILEBODY,       /* batch 9 (remote.md "1 MB 以上的文件"): id a root, path a file: its bytes, whole, at most YC_FETCH_MAX (64 MB),
                          for an editor whose core is another machine's (a local one reads or maps the file itself). RES_ERROR: not
                          there, or larger. The editor takes them (ui_res_take); not kept by the core's cache */
    RK_FILEHEAD,       /* plan 17 D5 (docs/mobile.md): id a root, n the bytes wanted (at most YC_FILEHEAD_MAX), path a text file
                          over 1 MB: "size \t cut (1: more after)" and a newline, then its start, ended at a line's end (a phone's
                          preview, without the whole file over the link). RES_ERROR: not there, not readable */
    RK_TERMS,          /* id a root: its shells running (core/term/termhost.c), a line each: slot \t number \t a run configuration's
                          name ("" a shell). One started in another root (CMD_TERM_OPEN's base): "@" and that root after the
                          number, no space. Every window's terminal panel takes its tabs from it: one opened by another window
                          shows here too, "+" takes a slot none runs, and the number after a shell's name is the core's, the same
                          everywhere. Ended ones are not in it (a window's tab of one stays, with its output) */
    RK_DESK,           /* plan 19 (core/remote/desk.c): this machine's remote desktop, JSON {allow, can (this machine can be
                          viewed: macOS, Windows), running (its agent), why (given up on, "" none), perms (the most a grant of it
                          can let, YR_PERM_*: with 64 the files, with 256 ports too; not there: a core that can give neither, 63), service, viewers: [{name, grant}]} */
    RK_BOT_HOME,       /* batch 21 BT8 (core/bot/bothome.c): id a bot: JSON {automations: [{id, name, prompt, schedule, grace, enabled, next, precheck,
                          runs_in, auto, agent, model, effort, last_status (YC_BOTRUN_*, -1 none), last_at, last_note, at, until, once, check_when,
                          fails, permission}], asks: [{id, kind (YC_ASK_*), thread, question, detail, options, payload, state (YC_ASKED_*), answer,
                          created, answered}] (the open ones first), memory: [{id, at, label, line, text, kind}] (lines waiting), waits: [threads
                          with a request: EV_SUMMARY's ask], doing: [threads working], recent: [{at, kind (0 a run, 1 a memory change, 2 work
                          sent out), title, status, thread, note, times, added, removed}] (newest first, 100), look: {at, state (YC_LOOKED_*), note, tokens, thread
                          (what it looked at)} (its last look, none without), looking (one is on its way), looks (it has them by itself), suggestions: [{id, what, why}]
                          (oldest first)} */
    RK_SERVERS,        /* plan 22 (core/ssh/servers.c): JSON {servers: [{id, name, alias, login, auth, key, jump (its name), group, tag, level,
                          projects (how many), last_at, password (one is in memory), test (YC_SRV_TEST_*)}], machine, broken (the file
                          could not be read: left alone)}, by group and name */
    RK_SERVER,         /* plan 22: path a server's id: its fields as CMD_SRV SET has them, and login, user_now, host_now, port_now, key_now
                          (as ssh resolves them, once known), keyprint (its host key in known_hosts), last_at, password, test {state,
                          why (YC_SSH_*), line, print, os, who, sudo (1 none, 2 asks, 3 free), at, ms, keyprint}. RES_ERROR: gone */
    RK_SSHCONF,        /* plan 22: the names in ~/.ssh/config: JSON {path, found, names: [{name, have}], more, match_exec, cut} */
    RK_SSHADDR,        /* plan 22: path one of those names: what `ssh -G` says it is: JSON {login, key, keys, jump, proxy, error} */
    RK_SRVLOG,         /* plan 22 (core/ssh/srvlog.c): what was done on the servers, newest first, n the page (YC_SRVLOG_PAGE); path its
                          filters, "server=<id>", "q=<words>", "status=<n>" (\x1f between), or "id=<row>" that one with its output:
                          JSON {rows: [{id, at, server, name, login, thread, title, turn, kind, text, cwd, sudo, by, status, exit,
                          ms, bytes, note, head, tail}], more} (core/ssh/ssh.h YC_SRVLOG_*) */
    RK_HOME_SERVERS,   /* plan 22 SV15: RK_SERVERS of this computer's core, whichever environment is current (proto/route.h
                          yc_res_home_kind): the servers an SSH environment may be on */
    RK_SRVDIR,         /* plan 22 step 4 (core/ssh/sshfile.c): path "<server's id> \x1f <folder>" ("": the login's home): that folder on the
                          server, proto/browse.h's lines (the path as the server resolves it first; a link to a folder is a folder).
                          Listed over SSH each time it is asked for. A client with the FULL grade's only */
    RK_SRVXFERS,       /* ... the files being sent and fetched, and the last ones done: JSON {list: [{id, server, name, thread (an agent's:
                          its conversation), up, remote, local, size, bytes, state (YC_SRVX_*), secs, error, exists (it failed because of
                          a file with that name), left (a part of it still on the server)}], going (how many are not over)} */
    RK_TREE,           /* plan 25 (core/git/wttrees.c): id a worktree attached to a thread (EV_TREES' id): "files \t uncommitted \t ahead \t
                          behind": files that differ from where it began, those not committed, commits past it, its base's commits it
                          does not have (-1 not known). Computed for the ones a client shows */
    RK_OWN_AT,         /* plan 25 OT11 (core/mcp/owncall.c): id a thread; path "log=<n>" or "thread=<n>": which row of it, or of its
                          sub-agents, is the call of ycode's tools that did that on a server, or that sent that thread out: "thread \t
                          seq", "0 \t 0" none. As of when it was asked for: a client asks again (ui_res_refresh) each time it needs it */
    RK_INTRO,          /* plan 26 step 2 (core/agent/intro.c): id a project: JSON {state: "idle" | "waiting" (others are written first) | "reading" (its
                          files) | "asking", error (why the last writing failed), stale (what it was written from has changed), lines: [{text,
                          mine (the person's words), fresh (what was written for such a line since)}] in the order of YC_INTRO_WHAT.., readme
                          (its README's first sentence), sources (the files it was written from, one a line), written (seconds since 1970),
                          agent, model} */
    RK_INTROS,         /* plan 26 step 3: what each project is, in a line, all of them (a list to choose members from): "id \t text \n" those known */
    RK_TURNFOLDERS,    /* plan 26 step 3b (docs/design/group/turn-folders.md; core/git/turnfolders.c): id a thread: what its turns changed in
                          the folders it works in besides its own (its group's members, its attached worktrees), a line each: "row \t turn \t
                          project \t worktree (0 none) \t files \t added \t removed \t missed (1: no snapshot of it was there in time, so not
                          known) \t path". RK_CHANGES with n YC_TURN_FOLDER and id a row: its files. turn 0: what the last going back
                          changed (CMD_REVERT seq 4 undoes it) */
    RK_TURNBACK,       /* id a thread, n a turn: what going back to after it would do in those folders, as they are now, a line each: "F \t
                          project \t worktree \t files put back \t files left as they are (someone else changed them since) \t commits made
                          since (they stay) \t 1 too many (none is put back) \t why it cannot be told", after it "L \t path" for the first
                          YC_BACK_NAMED left */
    RK_TURNMINE,       /* plan 26 step 3d: id a thread, n a member of its project group: whose the member's uncommitted changes are, a line
                          each: "o \t path" this thread's alone, "m \t path" its and others' ("others": the person, another thread, a turn
                          nobody looked before). Not listed: none of its. As of when it was asked for */
    RK_BOT_SKILLS,     /* plan 29 BR2: id a bot: JSON {skills: [{name, desc, own (it wrote it; false: installed), off, at, undo, path (its SKILL.md)}],
                          waiting: [{name, desc, at, thread, from, change}], gone: [{name, at}] (which can be undone), refused: [{name, why
                          (YC_BSKW_*)}]}. path a name: that one: {name, there, waits, change, at, from, files: [{path, script, state (0 as it was, 1
                          new, 2 changed, 3 gone)}], text (what waits, or is live: SKILL.md, then the others after a "==== path ====" line each;
                          a changed file line by line, "+ ", "- " or two spaces before each), cut} */
    RK_LEAD,           /* plan 30 (core/lead/works.c): id a project: its list of work, JSON {thread (its main conversation, 0 none), mode, pause (YC_LEAD_PAUSED,
                          _BROKEN), together, lands (what passed is merged by itself), who, today: {done, tokens}, works: [...], more (how many of the last ones are left out: YC_LEAD_MOST)}. Each of
                          works, in their order: {id, state, title, project, source, flags, thread, was, fails, backs, tokens, created, started, ended, asked
                          (since when it goes no further without the person), after: [ids], gone, gone_title, command, land (YC_LAND_*), unmerged (that in words), who, report (its beginning), whom, why,
                          item} (YC_WORK_*, YC_WORKF_*; whom it waits for, YC_FOR_*, YC_WAIT_*): a number that is 0 and a text that is none are left out.
                          {} it has none yet */
    RK_LEADDONE,       /* id a project, n a page: those that are over, the last first: {total, works: [... as above]}. path: those alone whose title
                          has it (NULL all), total too */
    RK_LEADLOG,        /* id a project, n a page: what happened, the last first: {total, decided (how many YC_WL_DECIDED there are), rows: [{id, at, kind
                          (YC_WL_*), whose (YC_BY_*), n, text (a YC_WL_DECIDED's: decided: {what, why, undo}), work, title}], weeks (page 0): [{from,
                          done, said, returned, tokens, lead_tokens, waited}]}. path "decided": of those alone, total too */
    RK_WORK,           /* id an item: as in RK_LEAD, with {done, brief, touches, watch, files, branch, tree, base, on: [ids], said: [{text, thread, seq}]},
                          its report whole, log: [... as rows above, the first first] */
    RK_CRONNEXT,       /* path a schedule (five fields of cron): "t1 t2 t3", when it would run next by this computer's clock (Unix s; fewer:
                          it is over then), "" never, "-" it is not a schedule (core/bot/auto.c) */
    RK_DIFFIMAGE,      /* plan 32 C1 (core/git/jobs.c): id, n and path as RK_DIFFFILE's, of a picture (PNG, JPEG): it before and after, "kind \t length
                          \t kind \t length" and a newline, then the two of those lengths, each YC_DIFFIMAGE_*: a picture as RK_IMAGE's (its longer
                          side at most YC_DIFFIMAGE_SIDE), or why it cannot be shown (a message id) */
    RK_FILEBYTES,      /* plan 32 C3 (core/fs/files.c): id a root, path a file that is not text: "size" and a newline, then its first
                          YC_FILEBYTES_MAX bytes as they are. RES_ERROR: not there, not readable */
    RK_KINDS
};
#define YC_FILEHEAD_MAX (1u << 20)
#define YC_FILEBYTES_MAX (1u << 20)   /* a file that is not text: its start shown in hex, more than this is not (said) */
#define YC_PROMPTS_MAX 300
#define YC_PROMPT_BYTES (16u << 10)
#define YC_BGOUT_TAIL (64u << 10)
#define YC_BG_CMD_MAX (8u << 10)   /* RK_BGCMD: a background task's command kept whole up to this; past it cut and marked */
/* F7 (core/git/history.c): RK_LOG id a root: "oid \t short \t author \t time \t parents' oids (spaces between) \t
 * branches and tags (", " between) \t subject" a line (the last 50); RK_COMMIT id a
 * root, path an oid: git show of it (stat and patch, cut at 512 KB); RK_CONFLICTS id a root, path a file: JSON
 * [{line, ours, theirs}] */
/* CMD_TRANSLATE's i1. SEND_RETRY, SEND_ORIGINAL (docs/design/agent/translation-send.md TS4): seq the person's message
 * (IT_USER, IT_STEER) whose translation before it was sent failed: translated again, or sent as written; s1 not used */
enum { YC_TRANSLATE_START = 0, YC_TRANSLATE_STOP, YC_TRANSLATE_SEND_RETRY, YC_TRANSLATE_SEND_ORIGINAL };
/* A message translated before it was sent: its item's detail is {"send": {state, lang, text, agent, model, error}}, state
 * one of these by name ("waiting", "running", "done", "failed", "original"); text what the agent got (running: so far),
 * error a message id ("core-...") or the CLI's words */
enum { YC_SEND_WAITING, YC_SEND_RUNNING, YC_SEND_DONE, YC_SEND_FAILED, YC_SEND_ORIGINAL };
/* CMD_UPDATE's i1: check now (told even when there is nothing new), download the one found, put it in place when the
 * core ends and start again (the client quits next: CMD_QUIT), stop a download */
enum { YC_UPDATE_CHECK = 1, YC_UPDATE_DOWNLOAD, YC_UPDATE_APPLY, YC_UPDATE_CANCEL };
#define YC_TRANSLATED_SEQS 512
/* a selection translated (translation-select.md SL5): its bytes sent, at most (longer: its start, at a character, marked cut) */
#define YC_SELTR_IN (8u << 10)
/* its key's path: "<lang>:<the FNV-1a 64 of its text cut at YC_SELTR_IN, 16 hex digits>" (both sides make it so; cap 48 is enough) */
void yc_seltr_path(char *out, size_t cap, const char *lang, const char *text, size_t n);
enum { YC_SYNTAX_NEW = 1, YC_SYNTAX_REVEAL };   /* CMD_SYNTAX's ops */
enum { YC_STASH_PUSH = 1, YC_STASH_APPLY, YC_STASH_POP, YC_STASH_DROP };   /* CMD_GIT_STASH's ops */
#define YC_STASH_MAX 50
enum { RES_SNAP = 1, RES_DELTA, RES_SAME, RES_ERROR, RES_GONE };
/* how soon it is wanted: on screen, likely next, open but not seen (the core's lanes order by it too) */
enum { YC_PRIO_VISIBLE = 0, YC_PRIO_PREFETCH, YC_PRIO_BACKGROUND };
enum { RES_PRIO_MASK = 0xff, RES_FRESH = 0x100 };   /* CMD_SUB i3: RES_FRESH asks to compute it again even when current */

typedef struct {
    int kind;          /* RK_* */
    int64_t id;        /* a root, a thread, or 0 */
    int n;             /* a page, a turn; 0 */
    const char *path;  /* relative; NULL none */
} yc_rkey;

#define YC_TERMS 8   /* terminals (shells) a root may have at once: the terminal panel's tabs */
#define YC_TERM_CREDIT (1u << 20)     /* a shell's output the UI may have not taken yet (CMD_TERM_ACK) */
#define YC_TERM_ACK_STEP (64u << 10)
#define YC_TERM_ACK_STEP_REMOTE (8u << 10)   /* batch 9: a window on a remote core acks this often (below the smallest credit's half) */
#define YC_TERM_CREDIT_MIN (32u << 10)       /* a remote client's terminal credit at the least (transport.md "远程终端") */
#define YC_TERM_REMOTE_WINDOW 0.15           /* seconds of a remote client's delivery rate its credit covers */
enum { GIT_COMMIT_AMEND = 1, GIT_COMMIT_PUSH = 2 };   /* CMD_GIT_COMMIT i1 */
enum { YC_SWITCH_PLAIN, YC_SWITCH_CREATE, YC_SWITCH_TRACK, YC_SWITCH_DETACH };   /* CMD_GIT_SWITCH i1 */

#define YC_SUMMARY_UNSEEN (1ull << 48)   /* EV_SUMMARY's base */
#define YC_SUMMARY_AUTO (1ull << 49)     /* EV_SUMMARY's base: YCode answers its requests (batch 15 AA) */
#define YC_SUMMARY_AUTO_SHIFT 50         /* EV_SUMMARY's base from this bit: how many it answered so, at most YC_SUMMARY_AUTO_MAX */
#define YC_SUMMARY_AUTO_MAX 0x1fff
#define YC_SUMMARY_LISTED (1ull << 63)   /* EV_SUMMARY's base: it does an item of a list of work (plan 30) */
#define YC_AUTO_OPTION "_auto"           /* CMD_SET_CONFIG's s1 (and a draft's choices' key): the switch, s2 "1" or "0"; the core's, never the agent's */

typedef struct yc_msg {
    int kind;
    int64_t project, thread;
    int seq;
    uint64_t ver;      /* an offset or version where the kind says (EV_TERM_DATA, CMD_TERM_ACK, EV_RES) */
    uint64_t base;     /* EV_RES: the version a delta applies to */
    int i1, i2, i3;
    char *s1, *s2, *s3, *s4;
    char *blob;        /* EV_RES's data: nblob bytes, then a NUL that is not counted */
    size_t nblob;
    /* routing, inside a process only (not on the wire, proto/route.h): from, the client a command came from (its
     * id, 1..YC_CLIENTS; 0 the core's own); to, an event's clients (a bit each, bit id-1), 0 as its kind's audience */
    uint32_t from, to;
    struct yc_msg *next;
} yc_msg;

/* Text the core shows the person (a toast, an error, a permission's title) goes as a message id,
 * never in English (R5: the language is the client's): YC_T("core-db-failed") for a fixed one,
 * yc_t("core-save-failed", path, NULL) with up to two variables ($a, $b). The client turns it into
 * its language (ui/lang/tr.c yc_tr_core); text from outside (git's stderr, an agent's error) goes
 * as it came, with no mark. The mark is a leading \x01, then the id, each variable after a \x1f. */
#define YC_T(id) YB_T(id)   /* (ybase's base/util.h: the same bytes) */
#define yc_t yb_t           /* malloc'd */

yc_msg *yc_msg_new(int kind);
void yc_msg_free(yc_msg *m);
yc_msg *yc_msg_clone(const yc_msg *m);   /* a copy with its own strings (next NULL) */
/* a key into m's fields (i1, thread, i2, s1: s1 copied), and back (path points into m) */
void yc_msg_set_key(yc_msg *m, yc_rkey k);
yc_rkey yc_msg_key(const yc_msg *m);
bool yc_rkey_eq(yc_rkey a, yc_rkey b);

/* A queue between two threads (one each way). It counts what it holds, so a producer that runs
 * ahead of its consumer shows (CLAUDE.md: 一切都有上限). */
typedef struct yc_queue yc_queue;
typedef struct {
    size_t count, bytes;             /* held now (bytes: the strings' lengths, a rough measure) */
    size_t peak_count, peak_bytes;   /* the most it held at once */
    size_t total;                    /* messages that went through */
} yc_queue_stats;
yc_queue *yc_queue_new(void);
/* Appends m; true when the queue was empty before, so the consumer needs waking (a consumer
 * takes everything at once, so after that the next push wakes it again). */
bool yc_queue_push(yc_queue *q, yc_msg *m);
/* Takes every queued message, oldest first; NULL when empty. */
yc_msg *yc_queue_take_all(yc_queue *q);
void yc_queue_get_stats(yc_queue *q, yc_queue_stats *out);
void yc_queue_free(yc_queue *q);   /* what it holds freed with it (no other thread may use it any more) */
size_t yc_msg_bytes(const yc_msg *m);   /* its strings' bytes (EV_TERM_DATA and the like: i1 for s1) */

#endif
