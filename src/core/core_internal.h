/* What the core's own files share: the state they own (projects, threads,
 * items), the normalized events drivers report, and the driver interface.
 *
 * Everything here runs on the core thread (or its pool, where noted). The UI
 * only ever sees EV_* messages (proto/msg.h); it never touches these structs.
 * core/ never includes ui/ or CUI (tools/check-deps.sh).
 *
 *   core.c            the loop, command dispatch, startup and shutdown; the in-process link (proto/link.h)
 *   state.c           projects, threads, items, the event API below
 *   projsum.c         EV_PROJECT_SUMMARY: what each project's threads are at, counted again at a loop turn's end (batch 14)
 *   spaces.c          batch 23: the spaces (groups of projects), CMD_SPACE, CMD_PROJECT_SPACE, EV_SPACES
 *   store.c           SQLite persistence (items upserted, WAL; the hot statements kept prepared); storewt.c its worktrees; storesearch.c what was
 *                     said, looked for; storelook.c a bot's looks and suggestions; storelead.c the lists of work (plan 30); storetask.c the background tasks;
 *                     storeturns.c what turns changed in other folders
 *                     (store_internal.h: what the two share)
 *   lanes.c           the core's lanes on the thread pool (os/sched.h): every job goes through them, never uv_queue_work
 *   res.c             resources (res.h): who subscribes to which key, computing them, versions, EV_RES
 *   parts.h           a list in one string, a part at a time (not strtok: its place is the whole process's)
 *   shrun.c           a shell command kept going, its whole group ended with the core (shrun.h): a bot's watch, a background task
 *   settings.c        the settings window's values: kept, stored, sent to the clients (EV_SETTINGS); the core's own keys
 *   agent/            the agents
 *     agents.c        the agent catalog (built in + agents.json): profiles (accounts, providers), their environment
 *     catalog.c       each agent's models and levels (from its sessions and from probes with no turn) and the person's
 *                     last picks: the options a draft, an old thread or a switch not made yet shows (RK_AGENTOPTS)
 *     accounts.c      an account or provider added, changed or removed from the settings window: agents.json
 *     isocheck.c      whether a CLI keeps accounts apart, tried in an empty folder before one is used (isocheck.h)
 *     logintext.c     what the CLIs' login commands print, read; what a turn's error is about (logintext.h)
 *     isolate.c       accounts of one CLI kept apart: what an account's folder needs (isolate.h)
 *     providers.c     a provider's models as its API lists them; yc_api_req (core/net's bridge)
 *     modellist.c     that list's shapes parsed, where a base URL's list is (pure)
 *     login.c         the CLIs' logins driven from the window (claude auth, codex app-server's account methods)
 *     (YAgent's rpc/acp.c: JSON-RPC over a child's stdio, rpc/jsonl.c the lines; third_party/yagent)
 *     yahost.c        what the core gives YAgent's drivers (drv/driver.h ya_host): the threads' fields, its functions, the loop
 *     (YAgent's drv/acp.c, claude.c, codex.c, pi.c: the drivers: ACP v1, Claude Code's stream JSON, codex app-server, pi's RPC)
 *     (YAgent's tool/acp_meta.c: what ACP agents put in _meta, by meaning)
 *     modes.c         the agents' permission modes compared: rank, which ask for nothing, the widest an agent has (G45, BT3)
 *     handoff.c       a thread's conversation as text for the agent it is switched to
 *     roles.c         batch 8: roles (roles.json, RK_ROLES, CMD_ROLE), what a session gets of its role
 *     knows.c         what a conversation's session was told of itself (its role, a bot's rules, skills and memory, its group), and before a message what
 *                     is otherwise now (knows.h; its row: `told`)
 *     sessfiles.c     the files a Claude session starts with (MCP configs, its role), written on the pool before it (SC21)
 *     roles_json.c    roles.json parsed and written (pure: fuzz_roles)
 *     skills.c        batch 8 step 4: RK_SKILLS, the skills on disk and who sees them
 *     skillmd.c       a SKILL.md's frontmatter (pure: fuzz_skillmd)
 *     (mcp/) (YAgent's mcp/mcplib.c: the MCP library and Claude's own servers parsed); mcpstate.c the library's state,
 *                     RK_MCP, CMD_MCP, what a session gets; mcptest.c "test connection" (ycode as an MCP client once);
 *                     mcpoauth.c a Codex server's OAuth login through its app-server (J45)
 *     skillsoff.c     J32, J33: skills turned off (skills-off.json), the catalog, a role's own; what a session gets
 *     skillinstall.c  J31: skills staged (cloned, copied), confirmed, installed with links, removed; skills.json
 *     import.c        Claude Code's and Codex's own session files read into items (no I/O; fuzz_import)
 *     (YAgent's tool/tooldetail.c: a tool call's detail from each agent's own fields)
 *     import_scan.c   finding those files (RK_IMPORTS) and making a thread of one (CMD_IMPORT_THREAD)
 *     intro.c         plan 26 step 2: what each project is: six lines kept, written by a text job from what is gathered of it (intro.h)
 *     introtext.c     ... the text side of it, pure: what is picked of a repository, the answer read, how it is kept (introtext.h)
 *     tasks.c         the background tasks agents start, kept and run by the core (tasks.h, tasks.md); tasktext.c their words (pure)
 *     errand.c        plan 26: agents sent to look something up for a conversation: queued, run (read-only), brought back (errand.h)
 *     textjob.c       a CLI asked once, its answer streamed, no session kept (Claude -p, Codex app-server ephemeral; TR2)
 *     direct.c        "test direct" (CMD_DIRECT_TEST): an endpoint asked once through core/llm, what it found in direct.json
 *     textparse.c     those CLIs' messages read, the translation's prompt (pure: fuzz_textjob)
 *     translate.c     a reply translated (docs/design/agent/translation.md): CMD_TRANSLATE, RK_TRANSLATION(S), the table
 *     seltr.c         a selection translated (translation-select.md): CMD_TRANSLATE_TEXT, RK_TEXT_TRANSLATION, an LRU in memory
 *     sendtr.c        a message of the person's translated before it is sent (translation-send.md): its item's detail
 *   clients.c         the clients and where each event goes (proto/route.h): in process, one; a core process's
 *                     connections, and the tray in the resident process (batch 11); EV_CLIENTS, EV_RAISE, EV_BYE
 *   remote/           batch 9 (docs/design/remote/): this machine's core reached from another
 *     bridge.c        `ycode --bridge`: what an SSH client runs here; the line (proto/bridgeline.h), then bytes both ways
 *     browse.c        RK_BROWSE: a folder's folders, for a remote window adding a project
 *     host.c          `ycode --remote-host`: the helper process, libnpf's; a device's service, a connection to the core
 *     service.c, servicetext.c  `ycoded service`: the core kept running by the system; which installed build is current; a core started apart
 *     hostcfg.c       remote/host.json: on or off, the direct listener, its key
 *     hostrun.c       the helper started, watched, started again (3 a minute at most); RK_REMOTE, CMD_REMOTE
 *     platfetch.c     a platform by its address: /.well-known/ycode-platform.json fetched, compared with the ones kept
 *     hostprobe.c     the helper's: the relay nodes probed (UDP, YCPROBE1), remote/nodes.json, the platform told
 *     hostlink.c      this host to an account by the browser: a link asked of the platform, polled, its claim code written
 *     devices.c       the devices that came remotely (remote/devices.json): RK_DEVICES, CMD_DEVICE (grade, revoke)
 *     envs.c          the environments this computer knows (remote/environments.json), EV_ENVS, CMD_ENV, their window states
 *     desk.c          plan 19: the remote desktop's host side: desk/desk.json, `ycode --desk-agent` started and watched,
 *                     CMD_DESK_OPEN's one-time grants (EV_DESK), CMD_DESK, RK_DESK; the platform's "yremote"
 *                     config fetched (again later when it was not), offered to the Windows service
 *     tools.c         this computer's files and ports for a remote client (CMD_TOOLS, EV_TOOLS): its channels carried to and
 *                     from `--tools-host` (src/desk/tools.c), libyremote's process for them; each side held to what the other took
 *     hostbuild.c     a host build fetched from this version's release when an SSH host lacks it (signed SHA256SUMS), EV_HOSTBUILD
 *   ssh/ (plan 22, docs/design/remote/servers.md; its own table: ssh/ssh.h) the servers agents and the person reach over SSH
 *   mcp/              ycode's MCP service for the agents it runs
 *     http.c          just enough HTTP/1.1: requests from a connection's bytes (fuzz_http)
 *     mcp.c           the service on 127.0.0.1: a token per thread, list / read / start / wait threads
 *     treetool.c      plan 25: create_worktree: what it checks, what it answers, the core's messages said to an agent
 *     leadtool.c      plan 30: worklist and set_work, for the conversation that keeps the list and the others of its project; set_steps, for one that does an item
 *     tasktool.c      start_task, check_task: what they check, the calls held for a moment (the tasks themselves: agent/tasks.c)
 *     errandtool.c    plan 26: look_into: what it checks (the errands themselves: agent/errand.c)
 *     searchtool.c    plan 29: search_threads: a bot's search of its conversations, begun, answered
 *     owncall.c       plan 25: a call of these tools and its row in the conversation told together (owncall.h: the row's "own")
 *   net/              every outgoing HTTP(S) request (docs/design/os/network.md; the ways are os/http_*)
 *     net.c           the host: URLs allowed, the queue, deadlines, redirects, limits, the proxy, the pool's bridge
 *     sse.c           server-sent events, bytes in, events out (pure: fuzz_sse)
 *     ws.c            WebSocket connections over os/wss_* (N9): the same rules, deadlines, limits, logs
 *   (YAgent's llm/: a model API asked directly, docs/design/agent/api-client.md: Chat Completions, Messages)
 *   git/              git, on the thread pool
 *     jobs.c          work on the pool: diffs, commit, push, checkpoints
 *     gitops.c        the git and gh commands those jobs run
 *     gitrepos.c      the repositories inside a folder, a repository's worktrees (the Git view)
 *     worktree.c      a thread's own worktree made on the pool (registered, cancellable, rolled back on failure); a thread's branch
 *     turnfolders.c   plan 26 step 3b: a turn's looks at the folders it works in besides its own, going back there, RK_TURNFOLDERS,
 *                     RK_TURNBACK, RK_TURNMINE (turnfolders.h); turnback.c the snapshots compared and the files put back (git; pure part: fuzz_git)
 *     wttrees.c       plan 25: the worktrees attached to a conversation besides its own (wttrees.h), EV_TREES, RK_TREE
 *     wtfound.c       plan 25: the ones an agent makes or goes into itself: git's list looked at around its turns, whose they are
 *     wtparse.c       git's list of worktrees read, what a command says about them (pure: fuzz_wtlist)
 *     storage.c       the storage page's worktrees and loose folders, sizes, keep/delete/restore, the auto clean
 *     history.c       the recent commits, a commit's patch, a file's conflicts and resolving one, the stashes (F7)
 *   group/            project groups (plan 26 step 3, docs/design/group/group.md)
 *     group.c         a group's members and its folder: made, changed, deleted; what its conversations are told of them (group.h)
 *     grouptext.c     that text: the members a line each, how to work across them (pure)
 *   lead/             a project's list of work and the conversation that keeps it (plan 30, docs/design/lead/; the rules lead.h, the lists leads.h)
 *     works.c         the lists in memory and in the database, EV_LEAD, RK_LEAD, RK_LEADDONE, RK_LEADLOG, RK_WORK
 *     push.c          what the program does by itself: an item started, looked at when its conversation is done, found in the main branch
 *     lead.c          what is asked of a list: CMD_LEAD, CMD_WORK, set_work done; a conversation taken over and given back
 *     handover.c      a conversation of the person's handed over: an item it goes on with itself, or that another one takes over from it
 *     keeper.c        the conversation that keeps a list: its part and the list told to its agent, what the person said in it
 *     woke.c          a turn the list woke it for: what came of it, on the message that began it
 *     commit.c        what an item's conversation changed, committed for it (the pool); uncommitted.c which of it, the message it wrote, what git's lists say of
 *                     submodules and of a conflict (pure: fuzz_work)
 *     land.c          an item that passed merged into the main branch, the main branch brought into its worktree, the submodules on both ways (git, the pool)
 *     ran.c           what an item's conversation really ran before it said that it is done (pure)
 *     pushrule.c      whom each item waits for, and so which one is started next (pure)
 *     workstep.c      what becomes of an item: everything that changes where one stands (pure)
 *     workargs.c      set_work's arguments read against the list, every mistake named (pure: fuzz_work); said.c whose words they are
 *     workjson.c      the columns of an item's row that are JSON (pure); leadtext.c what agents are told of the list (pure)
 *   bot/              bots (docs/design/bot/bot.md)
 *     bot.c           a bot's record and folder (a project of its own): made, deleted, its AGENTS.md before each turn
 *     botfiles.c      a bot's name checked, its AGENTS.md's text, when a schedule runs (pure)
 *     autocheck.c     what an automation's check says (changed or not, the new lines), one time and an end (pure)
 *     memlines.c      MEMORY.md as lines: kinds, the owner's, a turn's end reconciled, the edits (pure: fuzz_memlines)
 *     memory.c        a bot's memory kept: the record, its history and pending lines, the tools, RK_BOT_MEMORY
 *     skillrule.c     its own skills: what becomes of one after a turn, what a session is told of them (pure)
 *     botskill.c      ... kept: the live copy its sessions load, what waits for its owner, the undo, RK_BOT_SKILLS
 *     auto.c          its automations: schedules looked at, caught up or missed, runs recorded
 *     watch.c         the commands kept running for them (plan 29 BR3): started again when they end, given up, stopped whole
 *     botpack.c       plan 29 BR6: a bot as one piece of JSON, written and read (botpack.h; pure: fuzz_botpack)
 *     botmove.c       ... taken out of one computer, made on another: its files read and written on the pool
 *     look.c          plan 29 BR7: it has a look by itself: what lies there put together, an agent that can only read sent, its suggestions
 *     lookrule.c      ... when, what it is told, what it answers read (pure: fuzz_look)
 *     hook.c          their addresses on this computer: a POST to one wakes its bot
 *     wakebuf.c       what such a command prints: lines kept within bounds, gathered, given at a time (pure)
 *     bothome.c       its page: RK_BOT_HOME, which of its threads wait and work, what waits for its owner counted
 *     toolargs.c      what a bot says to its own tools: times, fields, a sentence for each mistake (pure: fuzz_toolargs)
 *     autotool.c      its tools over its automations: done in its owner's turn, else kept for them to agree to (BT5)
 *     asks.c          what it asks its owner: kept, shown, answered from anywhere, the answer back to the conversation (BT7)
 *     channel.h       a channel's adapter: inputs in, actions out, no I/O (docs/design/bot/channel-interface.md)
 *     channels.c      every channel there is (the table), its settings, its secrets put into a request (pure: test_channels, fuzz_channel)
 *     ch_test.c       a channel only the self tests have (YCODE_CHAN_TEST): what Telegram does not need, the interface carries (pure)
 *     ch_telegram.c   the Telegram channel: getUpdates long polling, replies, buttons (pure: fuzz_telegram, test_telegram)
 *     ch_feishu.c     the Feishu and Lark channel: the long connection's frames, replies, files (pure: fuzz_feishu, test_feishu)
 *     ch_feishu_card.c  what it says as a card: Markdown in its dialect, a question's buttons (pure, as those)
 *     ch_feishu_sign.c  an app there by scanning a code (pure, as those)
 *     chansign.c      the host of such a signing up: its requests, what it shows, the channel made of what it gives
 *     chanhost.c      the channels' host: an instance a channel, its HTTP and WebSocket (os/net, os/ws), its timers, backing off, what it keeps, the token file
 *     botchan.c       what a channel brings: repeats, who may ask, the thread a place talks in, the answer and its outbox
 *     chanfiles.c     the files with those messages (chanfiles.h): fetched into the bot's inbox/ first; the ones it sends, looked at
 *   fs/               the thread's folder
 *     files.c         the files panel and @ mentions: file operations; RK_FILE, RK_BACKUP, RK_DIR, RK_MARKS, RK_FILEINDEX
 *     watch.c         folder watches (FSEvents, ReadDirectoryChangesW, inotify): changes compute those resources again
 *     backup.c        the editor's unsaved text kept in the data dir
 *     themes.c        the user's theme files (RK_THEMES, watched), a sample written (S6)
 *     syntaxes.c      the user's language files (RK_SYNTAXES, watched), the core's language set held by its tasks, a sample written (Y4, Y5)
 *     attach.c        pictures pasted into the composer, kept in the data dir
 *     search.c        search across the folder, RK_SEARCH streamed from the pool (matching: text/searchmatch.c); replace all
 *     refs.c          lint step 5: a file's relative references looked for on disk (includes, imports, links, anchors)
 *     checkers.c      a file's problems on disk: ycode's checks and an installed checker (RK_PROBLEMS, lint step 2)
 *     format.c        formatting a document with its language's installed formatter (formatters.c: which, by extension)
 *     perms.c         the system's permissions for what the core's programs touch (RK_PERMS; os/perms.h): whose they are, Full Disk Access
 *   usage/            batch 13: the usage statistics (docs/design/product/usage.md; usage.h has the files' table)
 *     uparse.c        a line of an agent CLI's session file to its requests (pure: fuzz_usage)
 *     udb.c           usage.db: cursors, hourly sums, names, the dedupe ledger; prices of a request
 *     uindex.c        which files and when; the scan and the batches on the pool; RK_USAGE's extra
 *     uquery.c        RK_USAGE, RK_USAGE_HEAT from the sums
 *     qparse.c        a provider's quota or balance answer read into one shape; which way to ask a base URL (pure: fuzz_quota)
 *     quota.c         RK_QUOTA: asking (NET lane), keeping, backing off, the last answers in usage.db; a session's own limits
 *     qcli.c          a CLI's own account asked its own way (claude get_usage, codex rateLimits, agy /usage, omp usage)
 *     qsign.c         SigV4 request signing (AWS's and Volcengine's), for Volcengine's control plane (pure)
 *   term/             shells
 *     termhost.c      a root's shells (up to YC_TERMS, the terminal panel's tabs), each on a PTY; shared by its threads
 *     runconfig.c     a project's run configurations: .ycode/run.json, or commands recognized from its files
 *   update/           the in-app update (research/ycode-发布与更新设计.html, docs/releasing.md)
 *     manifest.c      the signed manifest: minisign (Monocypher) and the JSON, for this platform (pure)
 *     update.c        RK_UPDATE, CMD_UPDATE: the daily check, the download and its checks, putting it in place at the end
 *
 * Below the core: proto/ (msg.c: yc_msg and the queues; wire.c: a message as bytes; items.c: a thread's index, pages and
 * cut outputs), base/ (util.c: strings, buffers,
 * paths, the data dir), text/ (regex.c, searchmatch.c, rx.c, linediff.c), syntax/ (definition.c), and
 * os/: env.c (the login shell's environment), proc_*.c (short commands with captured output),
 * pty_*.c (forkpty, ConPTY; paused while the UI is behind), trash_*.c (the system trash, the file manager), selfupdate_*.c
 * (an update put in place), win32.c (UTF-16,
 * command lines, job objects). */
#ifndef YC_CORE_INTERNAL_H
#define YC_CORE_INTERNAL_H

#include "proto/envname.h"
#include "proto/msg.h"
#include "proto/items.h"   /* yc_review */
#include "base/util.h"
#include "os/fs.h"   /* files written, folders made, removed (docs/design/os/fs.md) */
#include "model/modelmeta.h"   /* models.dev's table (modelmeta.c, modelmeta_state.c) */
#include <stdbool.h>
#include <stdint.h>
#include <uv.h>
#include <yyjson.h>

#include "drv/driver.h"   /* (YAgent: the drivers, ya_driver / ya_host; ycode's structs below have its types' tags) */

typedef ya_driver yc_driver;

/* files attached to a prompt */
typedef ya_files yc_files;   /* b64: each picture's data, read and encoded on the pool (C3); labels: what the message calls
                              * each ("[Image 1]"), sent just before the picture (YAgent's ya_files_*) */
#define YC_IMAGE_MAX (10u << 20)   /* larger images are sent as links */
struct yb_pty;

/* ---- state ---- */

#define YC_UNLOAD_SECONDS 30.0   /* a thread's items stay in memory this long with no window looking at them (and no agent running) */

struct yc_botpack;   /* bot/botpack.h */
typedef struct ya_item {
    int seq, kind, status, resolved;
    yb_buf text;
    char *title, *input, *output;
    char *detail;         /* a tool's detail (agent/tooldetail.h): what its row and card draw, JSON; NULL none */
    char *tool_id;        /* the driver's id for a tool call */
    char *token;          /* a pending permission's reply handle, driver specific */
    char *msg_id;         /* the driver's message id of a text or thought item */
    uint64_t ver;         /* the items' version when it last changed (0: as read) */
    uint32_t out_full;    /* a tool's output read cut (proto/items.h): its length in the database, which has it whole; 0 whole here */
    uint64_t live_seen;   /* a running tool's output bytes come in (yc_ev_tool_output), kept or not */
    size_t live_len, live_cap;   /* SC19: output's length and room while it grows in place; cap 0: a plain string (whoever gives
                           * the output anew says so: output_given) */
    bool live_only;       /* dirty, but only by that output: written once the tool ends */
    /* K3: the index entry's counts, for the item as it was at ver (sizes_key = ver + 1; 0 not worked out) and text.len
     * sizes_len: the snapshot counts only items that changed; an append adds its own newlines */
    uint64_t sizes_key;
    size_t sizes_len;
    uint32_t lines, out_len;
    bool dirty;
    uint32_t flush_no;    /* SC7: the flush that wrote it last: undone when that one fails */
    size_t saved_len;     /* K5: its text's length when last written */
    double grew_at;       /* when text last came in (yc_ev_text) */
    double asked_at;      /* J52: a permission asked, the core's clock (yb_now); 0 none (or read back: expired anyway) */
    bool runs_on;         /* a tool that goes on past its turn (a sub-agent in the background, yc_ev_tool_runs_on): the turn's
                           * end leaves it running; its own end, or its agent's process going, settles it. Not kept */
} yc_item;

/* J54: tokens and money an agent spent (a turn's, or a thread's in all); usd < 0 not said */
typedef ya_spent yc_spent;
#define YC_SPENT_NONE YA_SPENT_NONE
#define yc_spent_tokens ya_spent_tokens

enum { YC_SETUP_NONE = 0, YC_SETUP_RAN, YC_SETUP_FAILED, YC_SETUP_LEFT /* not agreed to: not run */ };   /* yc_thread's wt_setup (worktree.c) */

typedef struct ya_conv {
    int64_t id, project;
    int64_t updated;                       /* when it was last saved (a turn ended, a title came): Unix seconds */
    char *title, *agent, *session, *branch, *worktree;
    int status;
    int seen_turn;                         /* batch 14 D1: the last turn the person saw the end of (CMD_THREAD_SEEN) */
    bool auto_approve;                     /* batch 15 AA3: YCode answers its requests "allow once" (threads.auto_approve) */
    bool bot_low;                          /* batch 21 BT3: a bot's thread others speak in (a group, a member's private chat):
                                            * at most YC_MODE_LOW, nothing answered for it, its own folder only (threads.bot_low) */
    int auto_approved;                     /* AA7: how many it answered so (since loaded; EV_SUMMARY's YC_SUMMARY_AUTO_SHIFT) */
    yc_item *items;
    int nitems, cap, next_seq;
    int text_seq, thought_seq, plan_seq;   /* the open streaming items of the current turn, -1 none */
    int dirty_from;                        /* the first item that may be dirty (an index), -1 none: the flush starts there */
    int turn;                              /* turns started so far; checkpoints are numbered by it */
    char *config_json;                     /* ACP-shaped configOptions, the format every driver reports in */
    char *bg;                              /* the agent's background tasks running, "id \t kind \t what" a line each (EV_SUMMARY's
                                            * blob), NULL none; the agent's whole list each time (yc_ev_background) */
    char *want_config;                     /* choices made before the session (a draft's): JSON {id: value}; read by the driver at
                                            * start (yc_want_get), each one gone once its session reports it in effect or it is
                                            * set then (yc_ev_config's apply_wanted) */
    char *config_now;                      /* J59: the options in effect as its agent last reported them, JSON {id: value}, kept
                                            * in its row: what the next session starts with after a crash or a lost session */
    const yc_driver *driver;
    void *drv;                             /* the driver's session state */
    char *resume_at;                       /* after a rollback: where the driver resumes the conversation on its next start */
    /* its items in memory or not (state.c): a thread from the database is read when the UI subscribes to its items
     * or a command needs them, and let go a while after neither does; its counts are right either way */
    bool loaded, loading;
    bool load_failed;                      /* SC8: its items could not be read the last time asked (not loaded: asked again, read again) */
    uint32_t counts_flush;                 /* SC7: the flush that wrote its counts last (as an item's flush_no) */
    bool uncut;                            /* SC7: a tool's output kept whole here, its write having failed: cut once it is written */
    yc_msg *deferred, *deferred_tail;      /* commands that wait for its items (a prompt, a revert), in order */
    uint32_t items_watched;                /* the clients subscribed to RK_ITEMS (a bit each): changes to its items go to them */
    uint64_t items_ver;                    /* goes up with every change to its items */
    uint64_t snapshot_have;                /* the version the last subscriber holds, for the snapshot once loaded */
    double unwatched_since;                /* since when no window has its items (yb_now): one let go of them, or they were made or read with none looking; 0 while one does */
    int total_items, last_seq;             /* kept in its row (store.h) */
    bool counts_dirty;
    int pending;                           /* permission requests not answered */
    int64_t turn_started_ms;               /* the current turn's start (Unix ms), 0 none */
    bool turn_unasked;                     /* G11: the turn running is one the agent began itself (yc_ev_turn_unasked): no
                                            * message of the person's, so the last one's time is not its */
    yc_review review;                      /* the last turn's changes, not looked at yet (turn 0 none): kept in its row */
    char *review_list;                     /* the new problems it brought (lint step 3; yc_review_list's lines), NULL none */
    char *usage;                           /* the context as the agent last said, "used size\tcost" (EV_USAGE): kept in its row */
    struct { int seq; int64_t started_ms, ended_ms; int tokens; } subs[YC_SUBAGENTS];   /* the sub-agent rows (kind agent)
                                            * of this turn and the ones still running from before: EV_SUMMARY's; their time and
                                            * tokens also go into the row once it ends ("agent \t seconds \t tokens", its first line) */
    int nsubs;
    struct yc_bg_state *bgs;               /* its background tasks' times and the ones just ended (state.c); allocated while it
                                            * has some, freed once it has none and the ended ones are past YC_BG_LINGER_MS */
    int64_t parent;                        /* a sub-agent's own conversation (yc_sub_thread): its parent thread and the row there
                                            * (parent_seq), 0 none; no session, no prompts, not in the thread list */
    int parent_seq;
    /* messages for after the running turn (CMD_PROMPT while it runs): kept in its row (schema 6), held after a
     * stopped or failed turn and after a restart */
    struct { int id; char *text, *files; int reports, from; char *cards; } queue[YC_QUEUE];   /* reports: G41's merged into it (0 the person's);
                                            * from: YC_FROM_*; cards: J60's, a JSON array, one per message from another thread in it */
    int nqueue, queue_ids;
    int steer_seq, steer_from;           /* the last row put into a turn that was not from the person, YC_FROM_* (should it come too late: kept as that one's) */
    bool queue_held, queue_due;
    bool rename_pending;                   /* renamed in ycode while its agent was not running: told the agent when its session is
                                            * ready (yc_driver.rename); till then the agent's own name for it is not taken. Not kept */
    double cancel_at;                      /* when a stop was asked (yb_now), 0 none; unresponsive past YC_STOP_GRACE */
    int revert_turn;                       /* G8: a rollback asked of the agent, applied when it answers; -1 none */
    bool revert_keep;
    int64_t origin;                        /* G40: the thread that started it (MCP start_thread), 0 the person (schema 14) */
    int64_t home;                          /* the project whose list it is in, 0 no row of its own (projsum.c yc_thread_home) */
    bool report_quiet;                     /* G41: start_thread's notify false: its turns' ends not reported to its origin (not kept) */
    int cap_wait;                          /* G46: its message waits in its queue for an agent to end (agents.startedAtOnce): its number among those that wait, the lowest has waited longest; 0 it does not */
    int last_end;                          /* G43: how its last turn ended: YC_END_* (mcp.c's reports) */
    int last_turn_secs;                    /* J60: how long its last turn took (s), for its report's card; 0 not known */
    yc_spent spent;                        /* J54: what its agents spent in all (threads.spent) */
    yc_spent turn_spent;                   /* J54: what the current (or last) turn spent: from its start */
    int turn_open;                         /* J50: the turn going, kept in its row as it begins and ends: one found at start
                                            * was cut off when the app went */
    bool interrupted;                      /* J50: found so at start (its note shown), until it goes on: its next message tells
                                            * the agent, its queue waits for that */
    int chain_saved;                       /* J56: the chain's state as last written (chain_save), -1 not yet */
    bool resume_auto;                      /* J50: an automation's run cut off by a restart, its bot's "go on": continued when found */
    char *said;                            /* J53: what the person said to it while another drives it, not yet passed on (its next
                                            * report carries it); at most YC_SAID_MAX */
    int taken;                             /* J53: the turn the person took it over at (threads.taken), 0 not taken */
    char *told;                            /* J57: its tell_driver progress (wait false) not yet passed on: with its next report,
                                            * as said; at most YC_SAID_MAX */
    struct yc_errand *errand;              /* plan 26: it was sent to look something up (agent/errand.h), until it ends; NULL else */
    int errands;                           /* plan 26: questions it sent out this turn (at most YC_ERRANDS_TURN) */
    int tells;                             /* J57: tell_driver calls this turn (at most YC_TELLS_MAX) */
    int asking;                            /* J57: the question it waits on an answer to (tell_driver wait true), 0 none: not
                                            * counted among the agents at work (G46) meanwhile */
    double ended_at;                       /* J58: when its last turn ended (yb_now), 0 none since start */
    double wake_at;                        /* J58: reports that came within YC_REPORT_THROTTLE of that start then, 0 none */
    unsigned facts_gen;                    /* J58: its report's git facts asked (mcp.c): an answer of an older one is dropped */
    bool facts_waiting;                    /* J58: its report waits for them (at most YC_FACTS_WAIT) */
    void *held_report;                     /* J58: that report, made as its turn ended (mcp.c), NULL none */
    double facts_until;
    uint64_t sess_files[3];                /* SC21: the files its session starts with, as written (agent/sessfiles.c YC_SF_*), 0 none */
    char mcp_tok[33];                      /* its token for ycode's MCP service (mcp.c), "" none yet */
    char *agent_next, *agent_next_model;   /* G20: the agent (and model) chosen for the next message, switched to when it is sent */
    char *agent_next_config;               /* the choices for that agent (JSON {id: value}), its session's start takes them; NULL none */
    char *pref_pending;                    /* the person's picks its agent has not taken yet (catalog.c), JSON {id: value}; not kept */
    char *role;                            /* batch 8: the role it runs as (roles.c), NULL the agent's own */
    struct yc_knows *knows;                /* what its session was told of itself (agent/knows.h): its role's background, a bot's rules, skills and memory, its
                                            * group's members; read from its row when it is first asked for */
    bool cut_off;                          /* ... its turn was cut off when the app went, and that row not written since */
    char *list_seen;                       /* plan 30: it keeps its project's list of work: the list as its session was told it last
                                            * (lead/keeper.c), NULL not at all, or lost from its context; at most YC_LEAD_TEXT */
    int part_told;                         /* ... and what its agent was told last of keeping one: YC_PART_* (lead/leads.h), in its row */
    bool keeps;                            /* ... and its agent began knowing that it keeps one (its instructions, its tools) */
    bool no_push;                          /* plan 30: its agent began with what it pushes going nowhere (yc_lead_no_push) */
    int turn_from;                         /* YC_FROM_*: who started its current (or last) turn (bot memory M1) */
    int64_t driven;                        /* J15: the thread that drives it (sent out by start_thread): no prompt of the person's */
    int64_t work_of;                       /* ... the project whose list it is in, or was (projsum.c), 0 not known */
    int64_t work;                          /* plan 30: the item of a list it does or did, 0 none: what tells it from the others its driver sent out (the one it does
                                            * now: yc_lead_work_of) */
    int driven_turns;                      /* J17: turns that thread sent it since the person last spoke there (in memory) */
    int starts;                            /* threads it started since the person last spoke in it, or an automation began its turn (in memory; mcp.c MCP_STARTS) */
#define YC_MENTIONS_MAX 4                  /* J10: roles named in a message; past it plain text */
    char named[YC_MENTIONS_MAX][40];       /* J10, J13: the roles (or agents) the person named in their last message */
    int nnamed;
    unsigned named_used;                   /* J11: the named ones already allowed a start this turn (a bit each) */
    int answered_seq;                      /* batch 9: the request last answered, and the client whose answer counted (its name: */
    char answered_by[48];                  /* "local", "device-<id>"), for another client answering it too ("answered elsewhere") */
    unsigned named_started;                /* J12: the named ones started this turn (start_thread with their role) */
    char *named_text;                      /* J12: the person's message that named them (the task when sent directly) */
    char *named_note;                      /* J10: appended to the next message the agent gets (taken by cmd_prompt) */
    char *refs_ns;                         /* B1: its checkpoint refs' install id ("refs/ycode/<it>/checkpoints/<thread>"); NULL: an
                                            * older thread's "refs/ycode/checkpoints/<thread>" */
    int wt_state;                          /* its worktree's YC_WT_* (worktree.c), YC_WT_NONE: none (the project's folder) */
    char *wt_error;                        /* why it could not be made (git's words), or NULL */
    int64_t wt_id;                         /* its row in the worktrees table, 0 none */
    int wt_setup;                          /* YC_SETUP_*: what came of its setup when it was made, in memory: start_thread's answer says it */
    int64_t at_tree;                       /* plan 25: the attached worktree (git/wttrees.h) its agent works in now, 0 its own folder or
                                            * not known; kept in its row (threads.at_worktree) */
    unsigned at_gen;                       /* ... goes up with each word of its agent about it: a look finished late is dropped */
    bool wt_making;                        /* `git worktree add` runs for it (made or made again): its folder not there yet,
                                            * so terminals asked for it wait (termhost.c); in memory */
    char *wt_base;                         /* the commit it started from (the row's base_oid), NULL not known */
    bool wt_merging;                       /* step 5: an update to its base left conflicts in it (EV_WORKTREE i2) */
    bool wt_busy;                          /* step 5: an apply or update of it runs */
    void *wt_wait;                         /* the message waiting for the worktree (core.c's pending prompt), NULL none */
    unsigned turn_gen;                     /* G1: a stop adds one; a prompt waiting for its checkpoint carries the number it was sent under */
    bool prompt_waiting;                   /* a prompt sent, its "before" checkpoint still being made: the agent not told yet */
    bool pinned, archived;                 /* the list's: kept in its row (schema 7) */
    int64_t snooze_until;                  /* out of the list until then (Unix s), 0 not; the core clears it when it passes */
    int64_t limit_until;                   /* its last turn hit a usage limit that resets then (Unix s), or lost the way to its model: it goes on then, 0 none */
    int limit_item;                        /* the error item that says so (its seq); below 0: a lost connection's (yc_limit_net) */
    int net_tries;                         /* turns that ended so one after another (yc_net_wait); in memory */
    bool unresponsive;
    int handoff_turn;                      /* its turns when its agent was switched (0 never): no rewinding past it */
    int handoff_from;                      /* the next message carries the conversation after this item (handoff.c): 0
                                              all of it (an agent new to it), n what happened since that agent left; -1 none */
    char *parked;                          /* the sessions it left, by continuation: {key: {agent, session, seq}} (JSON) */
    bool account_ok;                       /* AC1: its session goes on though another account of its CLI began it: the person
                                            * switched it there, or said to go on (schema 44) */
    bool handoff_sent;                     /* this turn's message carried the handoff: cleared when it ends well */
    double idle_since;                     /* when it last went idle with its agent running (yb_now), 0 not: hibernation's clock */
    yb_buf append;                         /* K1: text streamed this loop turn, not sent yet (append_seq's item) */
    int append_seq;
    struct ya_conv *next;
} yc_thread;

typedef struct yc_project {
    int64_t id;
    char *name, *path;
    int sort_order;                        /* its place among the projects (CMD_PROJECT_MOVE; EV_PROJECT i3) */
    char *icon;                            /* D6: the person's picture (a whole path), "-" its initials, NULL found in its folder;
                                            * "=text" a name of the person's in place of its initials (12-10, EV_PROJECT s3) */
    int64_t space;                         /* batch 23: the space it is in (spaces.c; EV_PROJECT ver), 0 none */
    bool group;                            /* plan 26 step 3: a project group (group/group.c), its folder ycode's */
    /* EV_PROJECT_SUMMARY (projsum.c): what was last sent, and whether to count again at the end of this turn of the loop */
    int sum_running, sum_waiting, sum_review, sum_error, sum_more;
    char *sum_list;
    uint64_t sum_ver;
    bool sum_dirty, sum_sent;
    struct yc_project *next;
} yc_project;

typedef struct {
    uv_loop_t loop;
    yc_project *projects;
    yc_thread *threads;
    char *data_dir;
    bool quitting;
} yc_core;

extern yc_core CORE;

void yc_emit(yc_msg *m);                       /* to the UI, from any thread */
void yc_core_handle(yc_msg *m);                /* runs one UI command (the loop calls it; so do the fuzz targets); does not free m */
void yc_format(int64_t root, int seq, const char *rel, const char *text);   /* CMD_FORMAT */
void yc_toast(const char *text, int tone);     /* 0 info, 1 success, 2 danger */

/* the settings (settings.c), core thread */
/* update/update.c: the in-app update (RK_UPDATE, CMD_UPDATE) */
void yc_update_start(void);     /* at start: its timer (the first check a minute later) */
void yc_update_cmd(int op);     /* CMD_UPDATE's i1 (YC_UPDATE_*) */
void yc_update_at_exit(void);   /* after the loop: a checked download put in place */
void yc_update_stats(unsigned long *checks, unsigned long *downloads, unsigned long *failures);
void yc_settings_load(void);                   /* at start, from the database */
void yc_settings_emit(void);                   /* EV_SETTINGS */
void yc_settings_set(const char *key, const char *value_json, int seq);   /* CMD_SETTINGS_SET */
bool yc_setting_bool(const char *key, bool dflt);
bool yc_setting_str(const char *key, char *out, size_t cap);   /* a string setting; false not set */
/* this computer's name as devices show it: the setting remote.name, else the system's host name without ".local";
 * system: the latter only (the settings page's placeholder) */
void yc_computer_name(char *out, size_t cap, bool system);
int yc_setting_int(const char *key, int dflt);
void yc_settings_free(void);
yc_project *yc_project_get(int64_t id);
yc_project *yc_add_project_named(const char *path, const char *name);   /* core.c: NULL name its folder's; NULL when one already */
void yc_remove_project(int64_t id, bool keep);   /* keep: its threads set aside with it (the person's), else deleted (a bot's) */
void yc_purge_kick(void);                        /* core.c (C7): deleted rows removed a step at a time from now */

/* who started a turn (docs/design/bot/memory.md: a bot's memory takes the owner's words from the owner's turns only) */
enum { YC_FROM_OWNER, YC_FROM_AUTO, YC_FROM_AGENT, YC_FROM_CHANNEL, YC_FROM_TIDY,
       YC_FROM_OWNER_CHAT };   /* BT3: the owner's own words, in their private chat on a channel (a group's are YC_FROM_CHANNEL) */
static inline bool yc_from_owner(int from) { return from == YC_FROM_OWNER || from == YC_FROM_OWNER_CHAT; }
static inline bool yc_from_channel(int from) { return from == YC_FROM_CHANNEL || from == YC_FROM_OWNER_CHAT; }
/* bots (bot/bot.c), the loop's */
void yc_bots_load(void);                        /* at start, after the projects */
void yc_bots_emit(void);                        /* EV_BOT each (a client's first view) */
void yc_bots_free(void);
void yc_bot_create(const char *name, const char *agent, const char *persona, int how, const char *lang);   /* CMD_BOT_CREATE; how YC_BOTNEW_* */
bool yc_bot_purpose_put(int64_t id, const char *text);   /* BT9: who it is, in its own words (agreed to: asks.c) */
bool yc_bot_full_access(int64_t id);            /* BT3: it asks for nothing */
void yc_project_rename(int64_t id, const char *name);   /* core.c: its name, saved and sent */
void yc_project_move(int64_t id, const char *path);     /* core.c: its folder (a bot's home after the data folder moved), saved and sent */
void yc_bot_delete(int64_t id);                 /* CMD_BOT_DELETE (and removing its project) */
int64_t yc_bot_of_project(int64_t project);     /* the bot whose folder it is, 0 none */
const char *yc_bot_agent(int64_t project);      /* that bot's agent, NULL none */
/* a thread in a bot's folder: its AGENTS.md written again on the pool, then go(thread, u) on the loop; false (go not
 * called) for any other thread */
bool yc_bot_before_turn(yc_thread *t, void (*go)(int64_t thread, void *u), void *u);
int64_t yc_bot_project(int64_t id);             /* its project, 0 none (or being made) */
bool yc_bot_paused(int64_t id);                 /* true when paused or gone */
bool yc_bots_on(void);                          /* (12-10) the setting bots.enabled: off (the default), no bot shown, made or run */
bool yc_bot_shown(int64_t id);                  /* bots on, and it is there */
#define YC_BOTS_MAX 64                          /* bots kept; past it a new one is refused, said so */
int64_t yc_bot_id_of(const char *ref);          /* "bot:<id>": its id, 0 not one's */
void yc_bot_def_set(const char *ref, const char *json, size_t n);   /* CMD_ROLE with a bot's id: its settings saved */
void yc_bot_set_agent(const char *ref, const char *agent);   /* YC_ROLE_BOT_AGENT */
char *yc_bot_folder(int64_t id);                /* malloc'd, NULL none */
void yc_bot_note(int64_t bot, int64_t thread, const char *title, const char *body, int tone, bool asks);   /* EV_BOT_NOTE: the owner told, wherever they are; asks: it wants an answer */
const char *yc_bot_name(int64_t id);             /* NULL: none */
void yc_bot_changed(int64_t id);                /* its EV_BOT again (auto.c: its next time, a run) */
void yc_bot_pause(int64_t id, bool paused);     /* CMD_BOT_PAUSE */
void yc_bot_limits_set(int64_t id, const char *json);   /* J51: CMD_BOT_LIMITS */
void yc_bot_projects_set(int64_t id, const char *json);   /* J55: CMD_BOT_PROJECTS */
bool yc_bot_may_go(int64_t bot, int64_t project);   /* J55: may its home's threads work there (asked at each call) */
bool yc_bot_auto(int64_t id);                   /* J51: its auto mode */
/* a bot's channels (bot/chanhost.c, bot/botchan.c, docs/bots.md), the loop's */
struct yc_ch_event;
void yc_chans_load(void);                        /* chanhost.c: at start (after the bots): the channels, their tokens read, started */
void yc_chans_stop(void);                        /* quitting: every one stopped, while the loop still runs */
void yc_chans_shutdown(void);
bool yc_chans_resident(void);                    /* one is on: somebody may write there: the core stays */
void yc_chans_bot_changed(int64_t bot);          /* its home, its pause, bots on or off: its channels started or stopped (0: all) */
void yc_chans_bot_gone(int64_t bot);             /* its channels deleted */
void yc_chan_command(int64_t bot, int op, const char *json);   /* CMD_BOT_CHANNEL */
bool yc_chan_send(int64_t chan, int64_t id, const char *ref, const char *text, const char *const *options, int noptions);   /* false: not now */
/* files (plan 29 BR4): one got into path (then yc_chanfile_fetched), one sent (the outbox's row: then yc_botchan_sent); false: not now */
bool yc_chan_fetch(int64_t chan, int64_t id, const char *ref, const char *path);
bool yc_chan_send_file(int64_t chan, int64_t id, const char *ref, const char *path, const char *name, int64_t size, int64_t mtime, bool picture);
bool yc_chan_sending(int64_t chan, int64_t id);        /* that file is on its way now */
size_t yc_chan_take_max(int64_t chan);                 /* a file got there, bytes at most; 0 none are */
void yc_chan_file_max(int64_t chan, size_t *file, size_t *picture);
void yc_chanfile_fetched(int64_t chan, int64_t id, bool ok, const char *why);   /* chanfiles.c */
char *yc_chanfile_stat(const char *path, int64_t *size, int64_t *mtime);        /* chanfiles.c, a pool thread's: the regular file there */
struct yc_chan_msg;
struct yc_out_file;
void yc_botchan_deliver(const struct yc_chan_msg *m);  /* a message judged, its files here: to its thread */
char *yc_botchan_reply_files(yc_thread *t, int64_t chan, const char *ref, const char *text, const struct yc_out_file *f, int n);   /* NULL sent, else why not */
const char *yc_chan_kind(int64_t chan);
const char *yc_chan_owner_addr(int64_t chan);  /* where to write to its owner, NULL none yet, or not known */
void yc_chan_owner_at(int64_t chan, const char *addr);   /* they wrote from there: kept (NULL: nothing) */
bool yc_chan_owner_low(int64_t chan);          /* BT3: what its owner says there runs a tier lower too */
bool yc_chan_claim(int64_t chan, const char *id, const char *addr);   /* no owner yet, and they set it up by scanning: theirs */
void yc_chan_signed(int64_t bot, int64_t id, const char *kind, const char *const *keys, const char *const *values, int n, const char *who);
void yc_botchan_greet(int64_t chan, const char *ref);   /* botchan.c */
void yc_chansign_command(int64_t bot, bool start, const char *json);   /* chansign.c: a channel by scanning a code */
void yc_chansign_bot_gone(int64_t bot);
void yc_chansign_shutdown(void);
struct yyjson_mut_doc; struct yyjson_mut_val;
void yc_chansign_put(int64_t bot, struct yyjson_mut_doc *d, struct yyjson_mut_val *root);   /* into RK_BOT_CHANNELS */
void yc_chan_pairing(int64_t chan, const char *id, const char *name, const char *addr);   /* no owner yet: the first to write, to confirm */
void yc_chan_request(int64_t chan, const char *id, const char *name);   /* someone not let in asked */
char *yc_chan_test_line(int64_t bot);            /* self tests: "state events sent restarts refused" of its channel */
void yc_botchan_event(int64_t chan, int64_t bot, const char *kind, const char *owner, const char *members, const struct yc_ch_event *e);
void yc_botchan_answer(int64_t chan, int64_t id, int choice, const char *from_id, const char *reply_to, const char *owner);
void yc_botchan_sent(int64_t chan, int64_t id, int result, const char *why, const char *msg);
void yc_botchan_turn_ended(yc_thread *t, const char *error);   /* a turn a channel's message began: its answer sent */
void yc_botchan_login_lost(yc_thread *t, const char *error);   /* a turn of a bot's failed: when its agent is signed out, its owner told on its channels */
void yc_botchan_tick(void);                      /* auto.c's tick: the outbox's answers due */
void yc_botchan_second(void);                    /* each second: the same, when one is due by now */
void yc_botchan_connected(int64_t chan);         /* it is again: what waited for that goes (with the next second) */
/* mcp.c's reply: 0 sent, 1 not a channel's turn, 2 too many, 3 no text, 4 its files looked at first (yc_mcp_files_done(no)), 5 why not (malloc'd); chan: where to */
int yc_botchan_reply_tool(yc_thread *t, const char *text, struct yyjson_val *files, int64_t no, int64_t *chan, char **why);
void yc_mcp_files_done(int64_t no, const char *text, bool error);   /* mcp.c */
void yc_botchan_permission(yc_thread *t, yc_item *it);   /* a channel's turn asks: the request to the bot's owner, with buttons */
bool yc_permission_answer(yc_thread *t, int seq, const char *option, const char *said);   /* core.c: answered from elsewhere; false already */
#define YC_BOT_MODE_FULL "full"                  /* BT3: a bot's permission as its settings say it: full access, whatever its agent calls it (none said: this) */
char *yc_bot_start_mode(int64_t id, const char *agent, bool *answer);   /* BT3: the mode its conversations start in there; *answer: YCode answers for it */
void yc_bot_mode_changed(int64_t project);      /* core.c: ... changed: its main conversation follows, the drafts' options too */
void yc_thread_low(yc_thread *t, bool low);     /* core.c, BT3: others speak in it (a tier lower), or not any more */
bool yc_bot_looks(int64_t id);                  /* BR7: it has a look by itself (look.h); off by default */
bool yc_bot_resume(int64_t id);                 /* J50: its runs cut off by a restart go on */
void yc_bot_caps(int64_t id, int *turns, int *minutes, int *tokens_k);   /* J51: its own caps, 0 the settings' */
bool yc_bot_still_ask(int64_t id, const char *words);   /* J51: words on its "still ask" list */
yc_thread *yc_bot_new_thread(int64_t project, const char *title, const char *prompt, const char *choices, bool low);   /* core.c: a thread titled so, sent prompt; low: a tier under the bot (BT3); choices its draft's (P5b: "bot_agent", "model", "thought_level"), NULL none */
yc_thread *yc_bot_new_thread_as(int64_t project, const char *title, const char *prompt, const char *files, int from, bool low);   /* the same, from (YC_FROM_*); files: a JSON list of paths, NULL none; low: others speak in it */
void yc_memory_tick(void);                      /* bot/memory.c: auto.c's tick (a tidy-up due at night) */
/* a bot's memory (bot/memory.c, docs/design/bot/memory.md), the loop's */
int64_t yc_bot_nth(int i);
yc_thread *yc_bot_home_thread(int64_t bot);     /* bot.c, the bot page: its main conversation, NULL none */
void yc_bot_home_claim(yc_thread *t);           /* a thread its draft made with "bot_home": its main conversation, when there is none */
void yc_bot_home_new(int64_t bot);              /* CMD_BOT_HOME_NEW */
void yc_bot_summary_changed(const yc_thread *t);   /* state.c: a thread's summary sent; a home's: its bot's EV_BOT again */
void yc_bot_home_changed(int64_t bot);          /* bothome.c: RK_BOT_HOME computed again */
int64_t yc_bot_of_thread(const yc_thread *t);   /* the bot whose conversation it is, or whose conversation sent it out (as a run's worker); 0 none */
int yc_bot_perms_open(int64_t bot);             /* its threads with a request waiting */
char *yc_bot_home_extra(int64_t bot);           /* RK_BOT_HOME's: the loop's part, for the pool */
void yc_bot_send(yc_thread *t, const char *text, int from);   /* core.c: a message into a thread from (YC_FROM_*): queued when it works */
void yc_bot_send_files(yc_thread *t, const char *text, const char *files, int from);   /* files: a JSON list of paths, NULL none */
void yc_thread_take_queue(yc_thread *to, yc_thread *from);    /* core.c: from's queued messages moved after to's */                      /* bot.c: the i-th bot's id, 0 past the last */
void yc_memory_load(void);                       /* at start, after the bots: a turn cut off reconciled */
void yc_memory_before_turn(yc_thread *t, int64_t bot);   /* a turn in its home about to start */
bool yc_memory_save(int64_t root, const char *rel, const char *data, size_t n);   /* P5a: CMD_SAVE_FILE in a home (false: an ordinary one) */
void yc_memory_turn_ended(yc_thread *t);         /* state.c: any thread's; a home's reconciled */
bool yc_memory_tool(yc_thread *t, const char *name, const char *text, const char *kind, const char *scope, char **now);   /* mcp.c */
void yc_memory_command(int64_t bot, int op, int64_t row, const char *s1, const char *s2);   /* CMD_BOT_MEMORY */
void yc_memory_forget_bot(int64_t bot);          /* its home taken down */
int yc_memory_pending(int64_t bot);              /* lines waiting for the owner */
char *yc_memory_extra(int64_t bot);              /* RK_BOT_MEMORY's: its home's folder */
/* a bot's own skills (bot/botskill.c, docs/design/bot/reach.md BR2), the loop's */
void yc_botskill_load(int64_t bot, bool cut);    /* at start (memory.c); cut: its last turn was cut off */
void yc_botskill_before_turn(yc_thread *t, int64_t bot);   /* what its owner changed by hand since */
void yc_botskill_turn_ended(yc_thread *t, int64_t bot, bool owner);
void yc_botskill_command(int64_t bot, int op, const char *name, int64_t at);   /* CMD_BOT_SKILL */
void yc_botskill_forget_bot(int64_t bot);
void yc_botskill_free(void);
int yc_botskill_pack(int64_t bot, struct yc_botpack *p);   /* botmove.c, on the pool: its live ones into p; how many could not be taken */
void yc_botskill_taken(int64_t bot);             /* it came from another computer: what is in its folder goes live */
int yc_botskill_waiting(int64_t bot);            /* waiting for the owner */
const char *yc_botskill_view(const yc_thread *t);   /* what is live now (skillrule.h's view), NULL not read yet, or it is not the bot */
char *yc_botskill_list(yc_thread *t);            /* a line a skill of its own, for its system prompt; NULL none */
char *yc_botskill_untaken(yc_thread *t);         /* before a message: what it wrote and was not taken, told once; NULL nothing */
struct yyjson_mut_doc; struct yyjson_mut_val;
void yc_botskill_waiting_json(struct yyjson_mut_doc *d, struct yyjson_mut_val *arr, int64_t bot);   /* the pool: RK_BOT_HOME's "skills" */
void yc_mcp_memory_done(int64_t thread, const char *text, bool error, bool asked);   /* mcp.c: a memory tool's answer; asked: kept for its owner to confirm */
/* a bot moved to another computer (bot/botmove.c, plan 29 BR6) */
void yc_botmove_command(int op, int64_t bot, const char *blob, size_t n, int seq);   /* CMD_BOT_PACK */
bool yc_botmove_put(int64_t bot, const char *folder, const struct yc_botpack *p);   /* the pool: its files, into the folder being made */
void yc_botmove_made(int64_t bot, const struct yc_botpack *p, int seq);             /* bot.c: it is there: its automations, its skills; told */
void yc_botmove_failed(int seq, const char *why);
bool yc_bot_pack(int64_t id, struct yc_botpack *p);   /* bot.c: the record's part; false: none, or being made */
void yc_bot_unpack(struct yc_botpack *p, const char *there, int seq);   /* bot.c: made here, on the agent `there`; p taken over */
char *yc_autos_json(int64_t bot);                     /* auto.c: as CMD_AUTOMATION_SET takes them, malloc'd, NULL none */
int yc_autos_take(int64_t bot, const char *json, int *left);   /* auto.c: made, off; how many */
/* automations (bot/auto.c), the loop's */
void yc_autos_load(void);                       /* at start, after the bots: runs left going marked unknown */
void yc_autos_free(void);
void yc_autos_tick(void);                       /* each second */
bool yc_autos_resident(void);                   /* one can fire: the core stays */
int64_t yc_autos_next(int64_t bot);             /* its soonest time, 0 none */
bool yc_autos_running(int64_t bot);
int yc_autos_stopped(int64_t bot);              /* BT4: its automations that stopped themselves (YC_AUTO_FAILS failures in a row) */
bool yc_autos_has(int64_t bot);                 /* one of it is on */
void yc_autos_forget_bot(int64_t bot);          /* a deleted bot's */
void yc_autos_turn_ended(yc_thread *t, const char *stop, const char *error);
void yc_autos_note(yc_thread *t, const char *note);   /* J52: a word on the run going in t (kept as the run's note when it ends) */
int64_t yc_autos_chain_bot(const yc_thread *t, bool *auto_on);   /* J51: the bot whose unattended run t is in, 0 none */
bool yc_autos_chain_capped(const yc_thread *t);   /* J51: its run reached a cap: no more work sent out */
bool yc_autos_wake_ok(yc_thread *t);              /* J51: a report may wake it for another turn (its run's caps) */
void yc_autos_turn_began(const yc_thread *t);     /* J51: it began a turn (counted for its run's chain) */
void yc_autos_approved(const yc_thread *t);       /* J51: a request answered by auto mode, counted for its run */
void yc_thread_force_stop(yc_thread *t);          /* core.c: its turn ended by ending its agent (a stop it did not take) */
void yc_queue_hold(yc_thread *t);                 /* J51: its queue waits (it is not woken by what comes) */
int64_t yc_spent_with_kids(const yc_thread *t);   /* J51: tokens it and the threads it started spent in all */
bool yc_permission_auto(yc_thread *t, yc_item *it);   /* J51: answered by its bot's auto mode (allowed once); false asked as before */
int yc_thread_mode_rank(const yc_thread *t);   /* agent/modes.c: 0 it only reads (plan, read-only) .. 3 anything; -1 not known */
extern const char *yc_answer_reason;   /* J52: set around a driver's answer: why ycode refused it (the agent is told, where it can be) */
void yc_auto_set(int64_t id, const char *json); /* CMD_AUTOMATION_SET */
struct yyjson_val;
const char *yc_auto_put(int64_t id, int64_t bot, struct yyjson_val *o, bool by_bot, int64_t *made);   /* the same from its fields; NULL done, else why not (a message id) */
#define YC_AUTO_APART 300                       /* seconds between two times of one its bot makes without a check */
bool yc_auto_baseline(int64_t id);              /* BT6: its check run now, only to compare with later; false: it has none */
void yc_auto_looked(int64_t id, bool ran, int rc, const char *out);   /* autotool.c: what that one said */
int64_t yc_auto_bot(int64_t id);                 /* 0: no such automation */
const char *yc_auto_name(int64_t id);            /* NULL: none */
bool yc_auto_checks(int64_t id, bool *changed_only);   /* it has a check */
bool yc_auto_once(int64_t id);
bool yc_auto_watches(int64_t id);                /* BR3: it is a command kept running */
bool yc_auto_hooked(int64_t id);                 /* it is woken by requests to its address */
bool yc_auto_watch_now(int64_t id);              /* that command started now; true: yc_auto_watch_looked says in a moment how it stands */
void yc_auto_watch_looked(int64_t id, bool running, int status, const char *said);   /* autotool.c */
int64_t yc_auto_of_run(const yc_thread *t);      /* the automation whose run t's turn is, 0 none */
char *yc_auto_when_text(int64_t at, char *out, size_t cap);   /* local, for a bot to read; out */
char *yc_auto_describe(int64_t id);              /* a line of it for its bot, malloc'd */
char *yc_autos_text(int64_t bot);                /* a line each, malloc'd */
void yc_auto_card(yc_thread *t, int64_t id, const char *name, const char *what);   /* autotool.c: a note in t with the automation's card; what: a message id ($a its name) */
/* a bot's tools over its automations (bot/autotool.c, BT5), the loop's: true: answered later (yc_mcp_auto_done(auto)), *id it */
bool yc_auto_tool(yc_thread *t, const char *name, struct yyjson_val *args, char **now, bool *error, int64_t *id);
char *yc_auto_tool_late(int64_t id);             /* its check is not over in time: what is said then */
void yc_mcp_auto_done(int64_t id, const char *text);   /* mcp.c */
/* what a bot asks its owner (bot/asks.c, BT7), the loop's */
#define YC_ASK_DAYS 14                           /* not answered in these it expires */
void yc_asks_load(void);
void yc_asks_free(void);
void yc_asks_tick(void);                         /* auto.c's: those too old */
void yc_asks_forget_bot(int64_t bot);
int yc_asks_open(int64_t bot);
char *yc_ask_tool(yc_thread *t, struct yyjson_val *args, bool *error);   /* ask_owner; what the bot is told */
char *yc_purpose_tool(yc_thread *t, struct yyjson_val *args, bool *error);   /* bot.c: set_purpose (BT9); what the bot is told */
void yc_ask_purpose(yc_thread *t, int64_t bot, const char *text);   /* who it is, kept for its owner to agree to */
char *yc_ask_auto(yc_thread *t, int64_t bot, const char *op, int64_t id, const char *fields, bool check, bool *error);   /* an automation it may not make ("create"), change ("update") or delete ("delete") by itself: kept for its owner */
char *yc_asks_text(int64_t bot);                 /* the automations waiting for the owner, a line each, malloc'd */
void yc_ask_answer(int64_t id, int how, int option, const char *text);   /* CMD_BOT_ANSWER; a channel's button */
const char *yc_ask_choose(int64_t id, int option);   /* a channel's button; its words, NULL: not open any more */
bool yc_ask_reply(int64_t id, int64_t bot, const char *text);   /* asks.c: their words, in reply to that question on a channel */
void yc_chans_each(int64_t bot, void (*row)(void *u, int64_t chan), void *u);   /* chanhost.c: a bot's channels that are on */
void yc_asks_owner_spoke(yc_thread *t, const char *text);   /* core.c: the owner began a turn there: its questions are answered by that */
void yc_botchan_ask(yc_thread *t, int64_t bot, int64_t ask, const char *text, const char *const *options, int n);   /* botchan.c: to the owner's private chats */
#define YC_RUN_TOKENS_K 20000                   /* BT4: a run's tokens (K), its workers' too, when its bot and the setting say nothing else */
void yc_auto_delete(int64_t id);                /* CMD_AUTOMATION_DELETE */
void yc_auto_run_now(int64_t id);               /* CMD_AUTOMATION_RUN */
int64_t yc_bot_now(void);                       /* the bots' clock (YCODE_NOW_OFFSET moves it on, for the self tests) */
void yc_conflict_take_cmd(int64_t root, const char *rel, int which, int how);
void yc_stash_cmd(int64_t root, int op, const char *s1);   /* git/history.c: CMD_GIT_STASH */
void yc_storage_command(int op, int64_t id, const char *path, int value);   /* git/storage.c: CMD_STORAGE */
/* agent/sessfiles.c (SC21): the files a Claude session starts with, written on the pool before it starts */
enum { YC_SF_MCP, YC_SF_LIB, YC_SF_ROLE, YC_SF_N };
bool yc_sess_files(yc_thread *t, void (*then)(int64_t thread, void *u), void *u);   /* then() once they are there; false: none to write (then() not called) */
bool yc_sess_file(int64_t thread, int which, const char *path, const char *text, size_t n);   /* one of them: there, with this text */
extern unsigned long yc_sess_files_late;   /* written on the loop after all: changed since */
extern bool yc_loop_may_write;             /* (the debug builds' check, core.c loop_write: that one let through) */
#include "core/agent/knows.h"
/* agent/roles.c (batch 8, docs/design/roles/roles.md) */
void yc_roles_load(void);                        /* at start: roles.json */
void yc_role_command(int op, const char *s1, const char *s2, const char *s3, const char *s4, int i2, const char *blob, size_t nblob);   /* CMD_ROLE */
char *yc_role_background_file(yc_thread *t);   /* Claude: its role's background as a file, NULL none */
char *yc_role_preamble(yc_thread *t, const char *prompt);   /* ACP: the first message with the background before it */
const char *yc_role_background(const yc_thread *t);  /* Codex: developerInstructions, NULL none */
char *yc_role_mode_on(const char *role_id, const char *agent);   /* its mode in that agent's words (another agent's, or none of its own: as wide), malloc'd; NULL it has none */
char *yc_role_want(const char *role_id, const char *draft_json);   /* a role's starting choices under the draft's */
char *yc_role_want_on(const char *role_id, const char *agent, const char *draft_json);   /* P5b: on that agent (another: no model, effort) */
const char *yc_role_agent(const char *role_id);  /* the agent a role runs on, NULL none */
const char *yc_role_name(const char *role_id);   /* NULL none (or deleted) */
/* J13, J14: who may be sent work. "role" a role's id or an agent's (its implicit role); named: the person named it
 * this turn. NULL may: else why not, with the next step (for the agent) */
const char *yc_role_may_call(const yc_thread *caller, const char *who, bool named);
char *yc_roles_roster(int max);
char *yc_roles_roster_ex(int max, bool choices);   /* choices: each one's models and efforts under it (list_roles) */
/* start_thread's model or effort ("model", "thought_level") for that agent: NULL fine, else why not (malloc'd, for the agent) */
char *yc_agent_choice_refusal(const char *agent, const char *category, const char *value);
const char *yc_role_start_choice(const char *role, const char *agent, const char *key, const char *asked, char **refusal);   /* start_thread's model or effort */
char *yc_skills_dirs(const char *root);
/* J30: what a running agent reports itself: lines made with yc_skill_report_add (own_row: a skill not in the folders
 * gets its own row), taken (NULL: none) and kept as its last report */
void yc_skill_report_add(yb_buf *b, const char *name, const char *desc, const char *path, const char *source, bool own_row);
void yc_skills_reported(const char *agent, char *lines);
void yc_skills_watch(bool on);   /* res.c: RK_SKILLS subscribed (counted): its folders watched while so */
const char *yc_bot_role(int64_t project);        /* bot.c: the bot whose folder that is, as its threads' role says it ("bot:<id>"), NULL none */
void yc_bot_threads_follow(int64_t project, const char *role, const char *was);   /* core.c: its home's threads on `was` take the bot's agent */
void yc_skill_command(int op, const char *s1, const char *role, int i2, int64_t root);   /* role: STAGE into its own folder */
/* agent/skillsoff.c (J32, J33) */
void yc_skills_off_load(void);
void yc_skills_catalog_refresh(void);
void yc_skill_enable(const char *name, bool on);
bool yc_skill_is_off(const char *name);
char *yc_skills_off_joined(void);
char *yc_skills_claude_settings(const yc_thread *t);
char *yc_skills_claude_plugin(const yc_thread *t);
bool yc_skills_codex(const yc_thread *t, void *doc, void *cfg, char **extra_root);
int yc_skills_catalog_size(void);
const char *yc_skills_role_list(const yc_thread *t);   /* ACP: its role's own skills, lines; NULL none */
bool yc_role_skills_listed(const yc_thread *t);   /* roles.c */
bool yc_role_skill_allowed(const yc_thread *t, const char *name);
bool yc_role_exists(const char *id);
bool yc_role_dir_name(const char *id, char *out, size_t cap);   /* its folder's name under <data>/roles (its own skills); false: none such */
void yc_skills_sweep(void);                      /* at start: .ycode-tmp-* left */
/* mcp/mcpstate.c (batch 8 step 5) */
void yc_mcp_lib_load(void);
void yc_mcp_lib_stop(void);
void yc_mcp_command(int op, const char *s1, const char *s2, const char *s3, int i2, const char *blob, size_t nblob);
char *yc_mcp_extra(const char *root);
char *yc_mcp_lib_claude_config(const yc_thread *t, bool *strict);   /* Claude: its library servers' --mcp-config file, NULL none; *strict: --strict-mcp-config (J43, J44) */
bool yc_mcp_own_off(int cli, const char *name);   /* J43: that CLI's own server turned off in ycode's sessions (YA_MCP_CLI_*) */
bool yc_mcp_own_off_any(int cli);
void yc_mcp_own_refresh(void);   /* J43: Claude's own servers read again (IO lane) */
void yc_mcp_oauth_start(const char *agent, const char *name);   /* J45 (mcpoauth.c): a Codex server's login, its URL to the page */
void yc_mcp_oauth_cancel(void);
void yc_mcp_oauth_stop(void);    /* at shutdown */
char *yc_mcp_oauth_line(void);   /* RK_MCP's "#login" line, NULL none */
void yc_mcp_lib_acp(const yc_thread *t, void *doc, void *servers, bool http);   /* ACP: added to session/new's mcpServers */
bool yc_mcp_lib_codex(const yc_thread *t, void *doc, void *cfg);
void yc_mcp_seen_set(const char *name, const char *status, const char *error, int64_t thread);   /* a server's last status (thread 0: a test) */
void yc_ev_mcp_status(yc_thread *t, const char *name, const char *status, const char *error);   /* J42: a server's, as a session saw it */   /* Codex: the thread's config's mcp_servers */
bool yc_role_mcp_allowed(const yc_thread *t, const char *server);   /* roles.c, J44 */
bool yc_role_mcp_only(const yc_thread *t);
bool yc_role_mcp_listed(const yc_thread *t, const char *server);   /* J44: named in the role's list */          /* agent/skills.c: the folders to scan and who reads each, on the loop */
bool yc_role_worktree(const char *role_id);                  /* the roster, a line each (for the agents, English); malloc'd */
char *yc_role_named_note(const char *const *ids, int n, bool keeps);   /* J10: what the main agent is told of the roles named; keeps: it keeps a list of work, what they do goes on that */
bool yc_still_ask(const char *words);          /* core.c: the person wants to be asked about these, whatever is answered by itself (Settings: agents.stillAsk) */
bool yc_role_mode_allowed(const yc_thread *t, const char *option, const char *value);   /* its role's ceiling (J1) */
/* agent/modes.c: the agents' own permission modes compared (G45, BT3) */
#define YC_MODE_LOW 2                            /* the widest a thread others speak in may run in: edits its folder, asks for the rest */
#define YC_MODE_FULL 3
#define YC_FULL_ARG_MODE "full-access"           /* YAgent's drv/acp.c: the mode that is an argument the agent starts with */
int yc_mode_rank(const char *v);                 /* 0 plans .. 3 anything; -1 not known */
bool yc_mode_full(const char *v);                /* asks for nothing at all (rank 3 has ones that still may) */
char *yc_mode_widest(const char *agent, bool *answer);   /* a bot's, a project group's: full access; answer: it has no such mode and asks, so YCode answers for it */
char *yc_mode_within(const char *agent, int rank, bool full);   /* the widest mode it has of at most that rank (full: asking for nothing), malloc'd; NULL not known */
char *yc_json_with(const char *json, const char *key, const char *value);   /* a JSON object's text with key set to a string (json NULL: a new object), malloc'd */
char *yc_config_current(const char *config_json, const char *category);   /* a configOptions JSON's option of that category or id, its value now, malloc'd */
char *yc_thread_mode(const yc_thread *t);        /* its permission mode: as reported, else as chosen; malloc'd, NULL not known */
const char *yc_agent_full_arg(const struct ya_agent *a);   /* agents.c: the argument it starts with to ask for nothing, NULL none (AA8) */
void yc_storage_tick(void);                      /* each second: the auto clean, hourly */
bool yc_wt_delete_row(int64_t id, bool force_branch);   /* worktree.c: a worktree by its row (the storage page, an attached one's card) */
bool yc_wt_restore_row(int64_t id);   /* git/history.c (F7): CMD_CONFLICT_TAKE */
void yc_themes_start(void);                      /* fs/themes.c (S6): the folder made and watched */
void yc_themes_stop(void);
void yc_theme_new(void);                         /* CMD_THEME_NEW */
void yc_themes_reveal(void);                     /* CMD_THEMES_REVEAL */
void yc_syntaxes_start(void);                    /* fs/syntaxes.c (Y4): the folder made and watched, the core's set built */
void yc_syntaxes_stop(void);
void yc_syntax_cmd(int op);                      /* CMD_SYNTAX (YC_SYNTAX_*) */
void yc_syntaxes_stats(yb_buf *b);               /* RK_STATS' "syntaxes" line */
/* Y5: the core's language set for a task, any thread: held until dropped (a set replaced meanwhile is kept for it); the
 * languages found in it are used only until then. Never NULL (the built-in set before the files are read). */
const struct yb_syn_set *yc_core_syn_hold(void);
void yc_core_syn_drop(const struct yb_syn_set *s);
char *yc_attach_shrink(const char *path);   /* fs/attach.c (F12, the pool): a picture too large shrunk to a PNG beside the pasted ones; NULL as it is */
char *yc_bg_output_path(int64_t thread, const char *task);   /* state.c, F5: a background task's output file, NULL none */
bool yc_bg_stoppable(yc_thread *t, const char *task);
bool yc_bot_name_ok(const char *name);          /* botfiles.c: letters, digits, spaces, hyphens, CJK; 1-40 characters */
char *yc_bot_agents_md(const char *name);       /* its AGENTS.md: the rules of its folder */
char *yc_bot_memory_view(const char *memory, size_t memory_n);   /* botfiles.c: what a bot is given of its MEMORY.md (its first lines, cut, noted) */
const char *yc_bot_memory_of(const yc_thread *t);   /* bot.c: the memory view a thread of a home that is the bot gets, NULL none (or not yet read) */
char *yc_bot_memory_news(const char *had, const char *now);   /* bot.c: what changed in it, as a message's opening; had NULL: all of it. NULL nothing to tell */
char *yc_session_instructions(yc_thread *t);     /* roles.c: its role's background and (a bot's home) its memory, for a system prompt; NULL none */
enum { YC_AUTO_WAIT, YC_AUTO_RUN, YC_AUTO_MISSED, YC_AUTO_GIVEN_UP, YC_AUTO_OVER };
struct yb_cron; struct yb_cron_clock;
/* botfiles.c: what a schedule due at next_at does now: YC_AUTO_RUN (*due the latest time due: within grace), _MISSED
 * (past it), _WAIT (not due); *next its next time after now */
int yc_auto_decide(const struct yb_cron *c, const struct yb_cron_clock *clock, int64_t next_at, int64_t now, int grace_min, int64_t *due, int64_t *next);
/* autocheck.c (pure): the same with one time (at) and an end (until); what a check said, how it is kept, its new lines */
int yc_auto_due(const struct yb_cron *c, const struct yb_cron_clock *clock, int64_t at, int64_t until, bool waits, int64_t next_at, int64_t now, int grace_min,
                int64_t *due, int64_t *next);
#define YC_CHECK_MAX (32u << 10)   /* a check's output kept and compared; past it cut, said so in it */
enum { YC_CHECK_SUCCESS = 0, YC_CHECK_CHANGED = 1 };   /* automations.check_when */
enum { YC_CHECKED_RUN, YC_CHECKED_SKIP, YC_CHECKED_SAME, YC_CHECKED_FIRST, YC_CHECKED_ERROR };
int yc_check_decide(int when, bool ran, int rc, const char *seen, const char *now);
char *yc_check_clip(const char *s);
char *yc_check_added(const char *seen, const char *now, size_t most);
yc_thread *yc_thread_get(int64_t id);
const char *yc_thread_cwd(yc_thread *t);       /* the worktree, else the project folder */
int64_t yc_root_of(const char *path);          /* the folder's root id (made the first time), the key of its resources */
const char *yc_root_path(int64_t id);          /* NULL: no such root */
bool yc_root_in_use(int64_t id);               /* a project's folder, or a thread's worktree, now */
int64_t yc_root_project(int64_t root);         /* the project it is of (its folder, or a worktree of it), 0 none */
void yc_emit_project(yc_project *p);
void yc_project_place(int64_t id, int64_t before);   /* core.c: CMD_PROJECT_MOVE; the ones whose place changed told */
/* spaces.c (batch 23) */
void yc_folder_to_trash(char *path, const char *serial);   /* files.c: a folder of ycode's own (taken), on the pool, after what has the same serial key */
char *yc_name_clean(const char *raw);        /* a name the person gave a space or a group, as it is kept (malloc'd); NULL: none, too long, control characters */
void yc_spaces_load(void);
void yc_spaces_emit(void);
bool yc_space_known(int64_t id);
void yc_space_cmd(const yc_msg *m);           /* CMD_SPACE */
void yc_project_space_cmd(const yc_msg *m);   /* CMD_PROJECT_SPACE */
bool yc_project_into_space(yc_project *p, int64_t space);   /* true when it moved: kept, not told yet */
void yc_emit_thread(yc_thread *t);
void yc_set_status(yc_thread *t, int status);
void yc_save_thread(yc_thread *t);
yc_thread *yc_thread_alloc(int64_t id, int64_t project);
void yc_thread_free(yc_thread *t);             /* shuts the driver and the shell down first */
void yc_flush_all(void);                       /* writes dirty items (at most 500 a call, C7) */
void yc_flush_everything(void);                /* all of them (shutdown) */
void yc_thread_truncate(yc_thread *t, int keep); /* drops items from index keep on (memory only) */

yc_item *yc_item_get(yc_thread *t, int seq);
/* its items: loaded when needed (state.c) */
void yc_thread_load(yc_thread *t);                          /* on the pool; deferred commands and the snapshot follow */
void yc_thread_defer(yc_thread *t, const yc_msg *cmd);      /* runs cmd (a copy) once its items are in */
void yc_items_sub(int64_t thread, uint64_t have, int client);   /* RK_ITEMS subscribed by a client (res.c) */
void yc_items_unsub(int64_t thread, int client);
bool yc_items_read(int64_t thread, yc_item **items, int *n);   /* a conversation's as the database has them, on any thread (as one opened reads them); false: not read. Theirs who asked: yc_items_free */
void yc_items_free(yc_item *items, int n);
void yc_emit_summary(yc_thread *t);                         /* EV_SUMMARY */
/* projsum.c (batch 14 D1): EV_PROJECT_SUMMARY, counted again for a project at the end of the loop's turn when one of its
 * threads changed */
void yc_projsum_init(uv_loop_t *loop);
int64_t yc_thread_home(yc_thread *t);                       /* the project whose list it is in, as it is now (t->home: as it was told last); 0 none */
void yc_project_dirty(int64_t project);                     /* one of its threads changed: counted again soon */
void yc_projsum_all(void);                                  /* every project's, counted and sent (start, a client come) */
void yc_projsum_forget(yc_project *p);                      /* what it holds, freed (the project goes) */
char *yc_project_icon_extra(int64_t id);                    /* core.c: RK_PROJECT_ICON's extra (D6) */
void yc_set_review(yc_thread *t, const yc_review *r);         /* NULL clears it; kept in its row, then EV_SUMMARY */
void yc_set_review_list(yc_thread *t, const yc_review *r, const char *list);   /* with its new problems (lint step 3) */
char *yc_review_text(const yc_thread *t);                     /* the row's and EV_SUMMARY's text: counts, then the list */
void yc_permission_settled(yc_thread *t);                   /* one waiting permission request was answered or expired */
void yc_emit_truncate(yc_thread *t, int seq);               /* EV_TRUNCATE, to a subscribed UI */
yc_item *yc_item_new(yc_thread *t, int kind);
void yc_item_emit(yc_thread *t, yc_item *it);  /* sends the whole item to the UI and marks it dirty */
bool yc_item_save(yc_thread *t, yc_item *it);   /* false: not written (still dirty: again with the next flush) */
void yc_item_dirty(yc_thread *t, yc_item *it);  /* to be written at the next flush */
void yc_add_note(yc_thread *t, int kind, const char *text);   /* IT_INFO / IT_ERROR / IT_USER, saved at once */
void yc_add_note_titled(yc_thread *t, int kind, const char *title, const char *text);   /* title: what the note is of ("auto:<id>", "ask:<id>") */

/* ---- normalized events, reported by drivers ---- */

void yc_ev_session(yc_thread *t, const char *session_id);
void yc_agent_gone(yc_thread *t);
void yc_agent_stop(yc_thread *t);   /* its agent ended on purpose (driver->shutdown) and what it left running settled (yc_agent_gone) */
void yc_appends_init(uv_loop_t *loop);   /* state.c: K1, the streamed text's appends sent at each loop turn's end */
void yc_appends_flush(yc_thread *t);     /* t's waiting append sent now (before another event of its items) */
void yc_save_resume(yc_thread *t);
enum { YC_ROLLBACK_FAILED = 0, YC_ROLLBACK_DONE = 1, YC_ROLLBACK_ASKED = 2 };
void yc_load_failed(yc_thread *t);     /* core.c SC8: its items cannot be read: what waited for them (a message goes to its queue, held) */
void yc_queue_kick(yc_thread *t);      /* core.c: its items are here: a queue that waited for them goes on */
void yc_queues_init(uv_loop_t *loop);  /* core.c: what starts the queued messages, on that loop; and closed */
void yc_queues_close(void);
void yc_rollback_lost(yc_thread *t, bool stopped);   /* core.c: the agent went (stopped: ended by ycode) before it answered one */
void yc_rollback_answered(yc_thread *t, bool ok);   /* core.c: the agent's answer to a rollback asked (Codex's thread/revert) */   /* G8: resume_at, limit_until, limit_item into its row */   /* G9: its agent's process ended (each driver's exit): what it left open is settled */
/* G3: the agent could not open the thread's stored session. Clears it, says so (note: a YC_T id), and returns
 * the text to send to the new session now: the conversation so far, ending with the message being sent */
char *yc_session_lost(yc_thread *t, const char *note);
#define YC_NOTE_ACCOUNT_STOP "account-stop"   /* AC1: the title of the error that says its session is another account's; the window offers to go on */
void yc_ev_account_stop(yc_thread *t, const char *why);
void yc_set_account_ok(yc_thread *t, bool ok);   /* ... and its row */
void yc_ev_text(yc_thread *t, bool thought, const char *msg_id, const char *text, size_t len);
/* upsert by tool id; NULL fields are left as they are; status < 0 keeps it */
void yc_ev_tool(yc_thread *t, const char *tool_id, const char *title, const char *kind, int status,
                const char *input, const char *output);
void yc_ev_plan(yc_thread *t, const char *entries_json);   /* [{content, status}] */
/* a sub-agent's step under the tool that started it (its tool's title, "Read: a.c"): a line after the kind in
 * the tool's text, at most YC_SUB_LINES of them; past them only counted */
void yc_ev_tool_note(yc_thread *t, const char *tool_id, const char *line);
/* the running tool goes on past the turn (a sub-agent the agent left running in the background): its row stays
 * running when the turn ends, until the driver reports its end or the agent's process goes (yc_agent_gone) */
void yc_ev_tool_runs_on(yc_thread *t, const char *tool_id);
/* a running tool's output as it comes, added to what it has (cut in the middle past 256 KB); the window told at most
 * every 100 ms. Once it ended, chunks are dropped: its whole output comes with yc_ev_tool */
void yc_ev_tool_output(yc_thread *t, const char *tool_id, const char *chunk, size_t n);
extern long yc_live_sent;
/* a tool's detail (agent/tooldetail.h) merged into what it has: objects key by key, anything else replaced */
void yc_ev_tool_detail(yc_thread *t, const char *tool_id, const char *detail);
/* the agent's background tasks now: lines "id \t kind \t what \t flags \t output file \t limit" (kind: shell, agent; the
 * fields after what may be missing; limit the ms the agent gives it, 0 none known), NULL none; sent in the summary when
 * they change. A thread with some is not idle to the sidebar though its turn ended. One that leaves the list is kept a
 * while as ended (YC_BG_LINGER_MS), how as yc_ev_bg_ended said (before or after it left), else YC_BG_END_LEFT */
void yc_ev_background(yc_thread *t, const char *lines);
/* how one of them ended (YC_BG_END_*); one the core does not know (never listed, or long gone): nothing. A failed, timed
 * out or killed one also leaves a note in the conversation */
void yc_ev_bg_ended(yc_thread *t, const char *id, int how);
/* a background task's command whole, as its agent started it (RK_BGCMD; the list's line has it cut at YC_BG_WHAT): kept while
 * the task is listed or just ended, cut at YC_BG_CMD_MAX */
void yc_ev_bg_command(yc_thread *t, const char *id, const char *cmd);
char *yc_res_bgcmd_now(yc_rkey key, size_t *n, char **err);
/* its agent's process is gone: its background tasks ended with it (YC_BG_END_GONE, a note each), the list empty */
void yc_bg_gone(yc_thread *t);
/* the notes of tasks ended while held are written at the release (a rewind: after the turns it cuts, not among them) */
void yc_bg_hold(yc_thread *t, bool hold);
void yc_bg_prune(yc_thread *t);   /* the ended ones past YC_BG_LINGER_MS dropped, the state freed once empty (a tick's) */
void yc_bg_free(yc_thread *t);
/* YC_BG_TASKS, YC_BG_WHAT: proto/msg.h */
#define YC_BG_CMDS (YC_BG_TASKS + YC_BG_ENDED)   /* commands kept whole a thread (RK_BGCMD): its listed and just-ended tasks' */
#define YC_SUB_LINES 200
/* options_json: [{optionId, name, kind}] with ACP kinds (allow_once, allow_always, reject_once, reject_always) */
yc_item *yc_ev_permission(yc_thread *t, const char *title, const char *detail, const char *options_json, const char *token);
/* a request that asks questions (proto/msg.h YC_QUESTIONS_KEY): `questions` the agent's array of them, each {id?, header,
 * question, options: [{label, description}], multiSelect?, isOther?, isSecret?} (Claude's and Codex's shapes); other_default
 * whether one takes a typed answer when it does not say. A permission item whose detail is the form */
yc_item *yc_ev_question(yc_thread *t, yyjson_val *questions, bool other_default, const char *token);
/* its answer as {question id: [answers]} from the option the UI sent ("answers:{...}" or "answer:label"); NULL another */
yyjson_doc *yc_question_answers(const yc_item *it, const char *option);
void yc_ev_config(yc_thread *t, const char *config_json);
void yc_ev_usage(yc_thread *t, int used, int size, const char *cost);
void yc_ev_commands(yc_thread *t, const char *commands_json);   /* ya_cmd_add's list; kept for the agent (drafts, old threads) */
/* one command into a list for yc_ev_commands: its description one line of at most YC_CMD_DESC bytes */
#define YC_CMD_DESC 240
#define YC_CMDS 400            /* commands a list keeps; past them, not listed */
/* the agent compacting its context: state 0 it starts (the row, running), 1 it is done, 2 it failed;
 * trigger "manual" or "auto" (NULL kept), tokens before and after (0 not known, kept) */
void yc_ev_compact(yc_thread *t, int state, const char *trigger, int before, int after);
void yc_ev_title(yc_thread *t, const char *title);
void yc_ev_turn_started(yc_thread *t);
/* G11: a turn the agent began by itself (after a background task's end, a message it took after its turn's end):
 * running, no message of the person's; its end is yc_ev_turn_ended as any. Nothing when one runs already */
void yc_ev_turn_unasked(yc_thread *t);
/* stop: "end_turn", "cancelled", "max_tokens", ...; error: shown as an error item (the turn failed) */
void yc_ev_turn_ended(yc_thread *t, const char *stop, const char *error);
void yc_ev_ready(yc_thread *t);                /* session open, nothing to send: back to idle */
/* A driver-specific marker for "the conversation as it was after this turn"
 * (a message id to resume at), kept on the turn's user item and persisted. */
void yc_ev_resume_point(yc_thread *t, const char *point);
const char *yc_turn_resume_point(yc_thread *t, int turn);   /* turn is 1 based; NULL when unknown */

/* ---- drivers ---- */

/* (the driver interface is YAgent's ya_driver: drv/driver.h) */
void yc_rename_flush(yc_thread *t);   /* a driver whose session became ready: a rename made meanwhile sent (state.c) */

/* the drivers (YAgent's YA_DRIVER_ACP, _CLAUDE, _CODEX, _PI); the host they run on: core/agent/yahost.c */
void yc_yahost_install(void);

/* ---- agents ---- */


/* An agent ycode can start: a built-in CLI, or a profile of agents.json (research/ycode-多账号与多供应商设计.html 2):
 * another of them (`base`) with a config folder of its own (an account), variables (a provider's endpoint, `${NAME}`
 * taken from the login shell's), its models */
typedef struct ya_agent {
    char *id, *name, *cmd, *detail;
    char *args[8];
    const yc_driver *driver;
    char *brand;                  /* whose mark it shows (yc_brand_for): its base's id for a profile */
    char *base;                   /* the agent it is a profile of, NULL a built-in or a whole entry of its own */
    char *home;                   /* its config folder (CLAUDE_CONFIG_DIR, CODEX_HOME...), ~ expanded; NULL the CLI's own */
    const struct yc_isolate *iso; /* how its CLI keeps accounts apart (agent/isolate.h), NULL: it has no accounts here */
    char *env[YC_AGENT_ENV];      /* NAME=value as written: ${NAME} expanded when it starts (yc_agent_env) */
    char *models;                 /* its models, JSON [{value, name}], NULL the agent's own report */
    char *continuation;           /* sessions of agents with the same one continue in each other (yc_agent_continuation) */
    char *url, *key;              /* a provider's API (a relay's, any): its base URL and key (as written: a ${NAME} expanded) */
    char *wire;                   /* Codex: "responses" (default) or "chat", the API it speaks to the provider */
    char *models_url;             /* where the provider lists its models, NULL: derived from url (providers.c) */
    char *provider;               /* whose API it is ("DeepSeek", the preset it was made from), NULL: the window guesses by url */
    char *quota;                  /* batch 13 (usage.md Q8): how its quota is asked, agents.json's "quota" object as JSON
                                   * ({kind, path, method, header, body, fields, unit, scale}); NULL: by its URL */
    char *quota_cred;             /* another credential its quota needs (Volcengine's AK/SK; new-api's access token), as written */
    char *api;                    /* api-client.md AP3: an endpoint asked directly only ("chat" / "messages"), no CLI: one of the
                                   * direct list (yc_direct_*), never an agent of a thread; NULL for every agent */
    char *full_arg;               /* the argument its CLI starts with to ask for nothing (yc_agent_full_arg), NULL none */
    bool allow_lan;               /* agents.json's allow_lan_http: http to a private network allowed (network.md N5) */
    bool user;                    /* from agents.json */
    bool disabled;                /* switched off (agents.json's {"id", "enabled": false}): not offered, not available */
    bool builtin;                 /* one of agents.c's own, maybe with an override in agents.json (its switch, args, env) */
    int nown_args;                /* the override's arguments: the last nown_args of args (shown to edit) */
} yc_agent;

void yc_agents_load(void);                     /* built ins, then <data dir>/agents.json */
const yc_agent *yc_agent_nth(int i);           /* the catalog's i-th, NULL past its end */
const yc_agent *yc_agent_find(const char *id);
/* api-client.md AP2, AP3: endpoints asked directly. The direct list is agents.json's entries with an "api" and no CLI
 * ({id, name, api: "chat" | "messages", url, key, models, allow_lan_http}); they are not agents. A provider profile
 * (url, on Claude Code's or Codex's driver) can be asked directly too */
const yc_agent *yc_direct_find(const char *id);   /* the direct list's */
const yc_agent *yc_direct_nth(int i);
int yc_direct_api(const yc_agent *a);              /* YA_LLM_CHAT / YA_LLM_MESSAGES, 0: it cannot be asked directly */
const yc_agent *yc_direct_resolve(const char *spec);   /* "api:<id>" (or a bare id): the direct list's, else a profile that can be; NULL */
/* agent/direct.c: "test direct" (CMD_DIRECT_TEST) and what it found, kept in <data dir>/direct.json */
int yc_direct_state(const char *id, const char **why);
void yc_direct_load(void);
void yc_direct_test(const char *id);

/* ---- text jobs (agent/textjob.c; docs/design/agent/translation.md TR2): an agent CLI asked once, nothing kept by it ---- */
#define YC_TEXTJOB_RUNNING 3          /* CLI ones at once (a process each, Node's for Claude); more wait */
#define YC_TEXTJOB_RUNNING_HTTP 6     /* asked directly at once (a request each; core/net's YB_NET_PER_HOST); more wait */
#define YC_TEXTJOB_QUEUE 32           /* waiting; past it yc_textjob_start refuses (0) */
#define YC_TEXTJOB_SECONDS 120.0      /* each one's deadline: past it ended, its process group with it */
#define YC_TEXTJOB_OUT (128u << 10)   /* its answer's bytes when the caller gives none; past it cut (at a character) and ended */
enum { YC_TEXTJOB_DELTA, YC_TEXTJOB_DONE, YC_TEXTJOB_FAILED };
/* DELTA: a piece; DONE: the whole text (cut: it was cut at the limit); FAILED: why (a message id, or the CLI's words). After
 * DONE or FAILED (or a cancel) nothing more comes */
typedef void (*yc_textjob_fn)(void *u, int what, const char *text, size_t n, bool cut);
typedef struct {
    const char *agent;     /* an agent of the Claude or Codex driver (a profile too), or "api:<id>": asked directly (AP8) */
    const char *model, *effort;   /* NULL: the CLI's own */
    const char *system;    /* its system prompt (replacing the CLI's) */
    const char *prompt;    /* the one message */
    const char *folder;    /* the empty folder it runs in: <data dir>/agents/<folder> */
    size_t max_out;        /* 0: YC_TEXTJOB_OUT */
    bool urgent;           /* someone waits for it (a selection's): ahead of the waiting ones that are not */
} yc_textjob_req;
uint64_t yc_textjob_start(const yc_textjob_req *r, yc_textjob_fn fn, void *u);   /* its id; 0 refused (queue full, not such an agent) */
void yc_textjob_cancel(uint64_t id);   /* its process ended; fn not called again */
void yc_textjob_shutdown(void);
const yc_agent *yc_textjob_agent(const char *want);   /* want's (when a Claude or Codex one), or "" / NULL: Claude, else the first installed */
char *yc_textjob_default_model(const yc_agent *a);    /* its cheapest by name (haiku, luna, mini, flash ...), else its default; NULL the CLI's */
char *yc_textjob_direct_model(const yc_agent *a);     /* asked directly: its list's cheapest by name, else its first; NULL none */
/* a direct text job's tokens into the usage statistics (usage/udb.c's source "ycode"; agent "api:<id>") */
void yc_textjob_usage_direct(const char *agent, const char *model, uint64_t in, uint64_t out);
char *yc_textjob_default_effort(const yc_agent *a, const char *model);   /* the model's lowest level, else "low" */
typedef struct {
    unsigned long started, done, failed, cancelled, timeouts, refused;
    int running, running_http, waiting, waiting_peak;   /* running: all; running_http: of them asked directly */
    uint64_t bytes_in, bytes_out, tokens_in, tokens_out;
} yc_textjob_stats;
void yc_textjob_get_stats(yc_textjob_stats *out);
/* one message of the CLI's output (pure: unit tests, fuzz_textjob): YC_TJ_*, text/n its words (a piece, the whole, an error) */
enum { YC_TJ_NONE, YC_TJ_DELTA, YC_TJ_RESULT, YC_TJ_END, YC_TJ_ERROR };
int yc_textjob_claude_msg(yyjson_val *msg, const char **text, size_t *n);
int yc_textjob_codex_msg(yyjson_val *msg, const char **text, size_t *n);

/* ---- translations (agent/translate.c; translation.md TR4, TR5) ---- */
#define YC_TRANSLATE_INPUT (32u << 10)   /* a reply's bytes translated; past it its start (at a character), the translation marked cut */
void yc_translate_cmd(const yc_msg *m);              /* CMD_TRANSLATE */
void yc_translate_thread_gone(int64_t thread);       /* its jobs stopped (its rows go with its row) */
void yc_translate_items_gone(int64_t thread, int seq);   /* items from seq on removed (a revert): their translations too */
void yc_translate_shutdown(void);
char *yc_res_translation_now(yc_rkey key, size_t *n, char **err);   /* RK_TRANSLATION: a job's, in memory */
/* ---- a selection translated (agent/seltr.c; translation-select.md SL3, SL5) ---- */
#define YC_SELTR_RUNNING 4                 /* at once; another asked meanwhile fails "busy" */
#define YC_SELTR_CACHE 32                  /* entries (running and done); past it the least recently used done one goes */
#define YC_SELTR_CACHE_BYTES (256u << 10)  /* the done ones' text together; past it the least recently used go */
#define YC_SELTR_OUT (32u << 10)           /* a translation's bytes; past it cut (textjob.c) and marked */
typedef struct { unsigned long started, done, failed, cancelled, reused, refused, evicted; int entries; size_t bytes; } yc_seltr_stats;
void yc_seltr_cmd(const yc_msg *m);        /* CMD_TRANSLATE_TEXT */
char *yc_res_seltr_now(yc_rkey key, size_t *n, char **err);   /* RK_TEXT_TRANSLATION */
void yc_seltr_get_stats(yc_seltr_stats *out);
void yc_seltr_shutdown(void);
char *yc_translate_prompt(const char *lang, const char *text, size_t n, bool *cut);   /* the message (agent/textparse.c: pure) */
const char *yc_translate_system(void);
const char *yc_lang_name(const char *code);               /* "zh-CN": "Simplified Chinese"; one not known as it is */
/* the language that text is in where its letters say so: "Chinese", "Japanese", "Korean". NULL they do not: one that shares its letters with others, or a
 * few characters among another one's words (textparse.c: pure) */
const char *yc_lang_seen(const char *text, size_t n);
uint64_t yc_translate_hash(const char *text, size_t n);   /* FNV-1a 64 */
/* the settings' agent, model and level for a translation (translation.agent, .model, .effort): *agent the agent's id; all
 * malloc'd (model, effort NULL: the CLI's own). NULL when there is one, else why not (a message id) */
const char *yc_translate_pick(char **agent, char **model, char **effort);

/* ---- a message of the person's translated before it is sent (agent/sendtr.c; docs/design/agent/translation-send.md) ---- */
#define YC_SENDTR_MAX 32   /* messages being translated at once (all threads); past it the next fails (it can go as written) */
#define YC_SENDTR_FLUSH_MS 33   /* pieces that came, the item pushed again at most this often */
/* translation.send on, the message the person's own (not "/", not a sub-agent's thread) and not in translation.sendLanguage
 * already. lang: that language (at least 24 bytes) */
bool yc_sendtr_wanted(const yc_thread *t, const char *text, char *lang, size_t cap);
/* the item seq (IT_USER, or IT_STEER when steer) translated now, into lang: its detail says how it goes; done, the user
 * message goes on (yc_prompt_send), the steered one into the turn (yc_steer_item) */
void yc_sendtr_start(yc_thread *t, int seq, const char *lang);
bool yc_sendtr_blocked(yc_thread *t);   /* a message of the person's not sent yet (being translated, or it failed): new ones wait */
bool yc_sendtr_cancel(yc_thread *t);    /* Stop: its translations stopped (failed: retried or sent as written); true when one was */
void yc_sendtr_cmd(yc_thread *t, int seq, int op);   /* CMD_TRANSLATE's YC_TRANSLATE_SEND_* */
bool yc_sendtr_live(int64_t thread, int seq);        /* being translated now */
void yc_sendtr_items_gone(int64_t thread, int seq);  /* items from seq on removed (a revert), or the thread (seq 0): stopped */
void yc_sendtr_shutdown(void);
/* agent/textparse.c (pure): */
const char *yc_send_system(void);
bool yc_send_needs_translation(const char *lang, const char *text, size_t n);   /* TS3: not in lang's script already */
int yc_send_state(const char *detail, size_t n, char **text);   /* YC_SEND_*, -1 not one; text: a done one's (malloc'd) */
char *yc_send_detail(int state, const char *lang, const char *text, size_t n, const char *agent, const char *model, const char *error);
/* core.c: the message the item seq is goes to the agent as text (its translation, or as written): its turn goes on */
void yc_prompt_send(yc_thread *t, int seq, const char *text);
/* core.c: the steered item seq into the running turn as text; false (not running, the agent cannot take it now): it is
 * marked skipped and queued as written */
bool yc_steer_item(yc_thread *t, int seq, const char *text);
void yc_queue_release(yc_thread *t);   /* core.c: its queue goes on after this turn (it was held for a message not sent) */

void yc_ev_tool_tokens(yc_thread *t, const char *tool_id, int tokens);
void yc_ev_steer_failed(yc_thread *t, const char *text);
void yc_ev_limits(yc_thread *t, const char *limits_json);   /* the agent's usage limits (msg.h), kept for it */
void yc_ev_limit_hit(yc_thread *t, int64_t resets);        /* the turn ending now hit a limit that resets then */   /* a steer the agent refused (its turn had ended): queued first */
void yc_queue_turn_ended(yc_thread *t, bool ok);   /* core.c: the next queued message after a turn that ended well, else held */
void yc_driven_send(yc_thread *t, const char *text, bool steer);   /* J16: a turn from the thread that drives it */
void yc_driven_stop(yc_thread *t);                /* J16: its turn stopped by the thread that drives it */
bool yc_driven_may_send(const yc_thread *t);      /* J17: under DRIVEN_TURNS_MAX */
bool yc_thread_named(const yc_thread *t, const char *who);
bool yc_permission_named(yc_thread *t, yc_item *it);
void yc_thread_named_started(yc_thread *t, const char *who);   /* J12: start_thread with a named role */
void yc_named_turn_ended(yc_thread *t);          /* J12: the named not sent: said, with "send it directly" */
void yc_ev_spent(yc_thread *t, const yc_spent *s);   /* a driver: what a turn (or a part of it) spent, added to the thread's */

/* J60: a message one thread sends another (a report, a task, more work), for its card: drawn from these, apart from the text
 * the agent is sent. from: the thread it comes from; body: the part of the text shown as markdown (byte offset and length in
 * it), cut the body's whole length when it was cut there (0 not cut) */
typedef struct {
    const char *kind;   /* YC_CARD_* */
    const yc_thread *from;
    int end;            /* a report's: YC_END_*, -1 none (a task) */
    bool waiting;       /* a report's: it waits for the person (a permission) */
    int files;          /* files it edited this turn, -1 not said */
    int64_t task;       /* a background task's end: which one, 0 none (yc_queue_untask) */
    int64_t work;       /* plan 30: the item of the list of work it is about, 0 none; name: its title, said where the thread is gone */
    const char *name;
    const char *command;   /* a background task's end (YC_CARD_ENDED): what it ran, ... */
    int since, secs;    /* ... the conversation's last item when it began, how long it went on */
    bool late;          /* ... it was not over in its time */
    size_t body_at, body_len, cut;
} yc_card;
#define YC_CARD_REPORT "report"
#define YC_CARD_TASK "task"
#define YC_CARD_MORE "more"
#define YC_CARD_TAKEN "taken"
#define YC_CARD_CONTINUE "continue"         /* J50: ycode's word to go on after the app went (no thread it is from) */
#define YC_CARD_INTERRUPTED "interrupted"   /* J50: a thread it drives was cut off when the app went */
#define YC_CARD_SAID "said"                 /* J53: what the person said to a thread it drives */
#define YC_CARD_BACK "back"                 /* J53: a thread the person took over, given back */
#define YC_SAID_MAX 2048                    /* J53: the person's words passed on at most (cut there, said so) */
#define YC_CARD_PROGRESS "progress"         /* J57: what a thread it drives said of how it goes (tell_driver, wait false) */
#define YC_CARD_ASK "ask"                   /* J57: a thread it drives asks it, waiting (tell_driver, wait true) */
#define YC_CARD_LOOK "look"                 /* plan 26: what its errands found, come after it could wait (agent/errand.c) */
#define YC_CARD_LEFT "left"                 /* plan 30: what of the list still waits for it, that keeps it (lead/push.c; no thread it is from) */
#define YC_CARD_MERGED "merged"             /* plan 30: an item is in the main branch, and something is to follow (lead/push.c yc_lead_then; name: its title) */
#define YC_CARD_ENDED "ended"               /* a background task it started is over (agent/tasks.c; no thread it is from, name: its title) */
#define YC_TELLS_MAX 3                      /* J57: tell_driver calls in one turn; past it refused */
#define YC_ASK_WAIT 600                     /* J57: an ask waits this long (s) for its answer: then "no one answered" */
void yc_queue_unreport(yc_thread *t, int64_t work);   /* plan 30: an item's account that waits in its queue is taken out: it was judged without it */
#define YC_REPORT_THROTTLE 20               /* J58: reports that come this long (s) after the thread's turn ended wait till then */
#define YC_FACTS_WAIT 5                     /* J58: a report waits this long (s) for its git facts: then sent without them */
void yc_queue_untask(yc_thread *t, int64_t task);   /* a background task's end that waits in its queue is taken out: its agent asked meanwhile, and was told */
bool yc_takes_reports(const yc_thread *t);          /* its agent takes a message while its turn runs, at its next step: what it is at goes on */
bool yc_report_into(yc_thread *t, const char *text, const yc_card *card);   /* a report into the turn that runs, at its agent's next step, as an IT_STEER (resolved YC_STEER_REPORT); false: none runs, it is being stopped, or its agent does not take it now */
#define YC_STEER_REPORT 1
void yc_queue_ask(yc_thread *t, const char *text, const yc_card *card);   /* J57: as yc_queue_report, waking it at once */
void yc_queue_report_json(yc_thread *t, const char *text, const char *card);   /* J58: a card made before (its JSON) */
void yc_queue_now(yc_thread *t, const char *text, const yc_card *card);   /* J58: not held after its turn (the person's doing) */
int yc_agents_working(void);                /* G46: agents at work now (a thread asking its driver not counted, J57) */
int yc_agents_most(void);                   /* G46: agents.startedAtOnce; 0 as many as there are */
int yc_agents_started(void);                /* ... at work now of those that agents started: what counts for an item of a list (its main conversation, and the person's own, take no place of theirs) */
bool yc_agents_room(const yc_thread *t);    /* G46: room for one more, this one */
void yc_queue_room(void);                   /* G46: a place freed: the threads waiting for one looked at, the one that has waited longest first */
void yc_chain_stats(unsigned *throttled, unsigned *asks, unsigned *answered, unsigned *cap_waits);   /* J57, J58: counts (RK_STATS) */
void yc_chain_answered(void);                /* J57: an ask answered (counted) */
void yc_chain_save(yc_thread *t);   /* J56: the chain's state into its row, when it changed */
char *yc_card_json(const yc_card *c, size_t base);
char *yc_work_ran(const yc_item *items, int n);   /* lead/ran.c: the commands of its last turn since it last changed a file, and which failed, as lines for who judges it; malloc'd */
bool yc_item_carded(const yc_item *it);   /* handoff.c: a message (IT_USER, IT_STEER) whose input is such cards: another thread's words, or ycode's; not the files a person sent with it */
void yc_queue_read(yc_thread *t, const char *json);   /* core.c: its row's queue, into it (YC_QUEUE at most: the first ones) */
char *yc_thread_facts(const yc_thread *t);   /* J54: its model, thinking, context, spending, last turn's time: a line for an agent */   /* J60: one card, a JSON object; base added to body_at (a merged message) */
void yc_queue_report(yc_thread *t, const char *text, const yc_card *card);   /* card NULL: none (the text alone) */   /* core.c, G41: a report for the thread into its queue, merged, started when idle */
enum { YC_END_DONE = 0, YC_END_ERROR, YC_END_STOPPED };
/* A sub-agent's own conversation: a thread under the parent's row (tool_id), made the first time (its title,
 * its prompt the first message), running; the driver reports its text and tools into it with the yc_ev_*
 * calls (no session of its own: no yc_set_status, no turns), and ends it. NULL: no such row. */
yc_thread *yc_sub_thread(yc_thread *parent, const char *tool_id, const char *title, const char *prompt);
yc_thread *yc_sub_thread_of(yc_thread *parent, const char *tool_id);   /* the one made, NULL none */
void yc_sub_thread_end(yc_thread *sub, bool failed);   /* a sub-agent row's tokens so far (its agent's count) */
void yc_want_put(yc_thread *t, const char *id, const char *value);   /* a choice made with no session: set once it has one */
void yc_emit_usage(yc_thread *t);   /* the context as last said (t->usage), when known */
/* worktree.c (docs/design/worktree/model-create.md, step 1). The worktree is made by a GIT task; the thread's first
 * message waits (t->wt_wait) until it is ready, then yc_wt_settled(t, true) sends it. Failed or cancelled: rolled back
 * (never left half made), yc_wt_settled(t, false), the thread kept with the reason until retried or moved to the folder */
void yc_wt_create(yc_thread *t, const char *opts, const char *message);
void yc_wt_back(yc_thread *t, int what, bool with_changes);
#define YC_IMAGE_FILE_MAX (20u << 20)      /* files.c: a picture's file read to be decoded, at most; past it: too large, said */
char *yc_image_blob(uint8_t *bytes, size_t got, int want, size_t *n, char **err);   /* files.c: its bytes (taken) decoded, as RK_IMAGE's; NULL and *err */
bool yc_safe_rel(const char *rel);         /* files.c: a path that stays in its folder */
void yc_git_changed_at(const char *repo);   /* jobs.c: a folder's git resources computed again (it changed) */   /* step 5: YC_WT_APPLY, _UPDATE, _MERGE_ABORT */   /* opts: JSON (worktree.c), NULL the defaults; message: the branch's name from it */
void yc_wt_cancel(yc_thread *t);        /* a stop while it is made */
void yc_wt_command(yc_thread *t, int what);   /* CMD_WORKTREE: YC_WT_RETRY, YC_WT_IN_PROJECT */
void yc_wt_startup(void);
void yc_wt_delete(yc_thread *t, bool force_branch);   /* CMD_DELETE_THREAD i1 1 (2: its branch too, its own commits with it), before the thread goes: its worktree deleted in steps (resumed after a crash) */
bool yc_wt_deletable(const yc_thread *t);
char *yc_wt_summary_extra(int64_t thread);
char *yc_wt_tree_summary_extra(int64_t id);   /* the same of an attached worktree (n YC_TURN_TREE) */
bool yc_wt_tree_back(yc_thread *t, int64_t id, int what, bool with_changes);   /* yc_wt_back of one attached to it */
char *yc_wt_paths_extra(void);          /* RK_REPOS's: the threads' worktree folders, as yc_store_wt_known's lines (id 0), at most YC_WT_PATHS_MAX (loop) */
void yc_wt_missing(yc_thread *t);       /* its folder is not there any more: "missing" (recreate, or the project's folder) */   /* RK_WTSUMMARY's: "deletable \t base oid" (loop) */   /* ycode made it, it is there, no other thread uses it */               /* rows left being made by the last run: rolled back, their threads failed */
void yc_wt_forget(yc_thread *t);        /* the thread goes: one being made is cancelled (and rolled back) */
void yc_emit_worktree(yc_thread *t);
void yc_thread_branch_later(yc_thread *t);   /* the branch of its folder, from the pool (EV_THREAD when known) */
void yc_pending_free(void *p);
size_t yc_clients_backlog(void);        /* clients.c: bytes waiting to go to the clients (B7: agents' output is not read past 32 MB) */
const char *yc_install_id(void);        /* core.c: this data folder's own (8 hex, kept in it): refs of two data folders never meet */
char *yc_checkpoint_prefix(const yc_thread *t);    /* its checkpoint refs' prefix, without the "/<turn>" (malloc'd) */
char *yc_checkpoint_ref(const yc_thread *t, int turn);
void yc_job_drop_refs(yc_thread *t, const char *repo);   /* jobs.c: its checkpoint refs deleted, in one transaction (B1) */
void yc_thread_delete(yc_thread *t);
#define YC_SUB_KEEP 64                  /* sub-agent conversations a thread keeps; older ones go (B9) */
void yc_prune_children(int64_t parent);    /* core.c: as CMD_DELETE_THREAD (its row, its sub-agents, EV_THREAD_GONE) */          /* core.c: a waiting message (t->wt_wait) freed */
void yc_mcp_worktree_settled(yc_thread *t, bool ready);   /* mcp.c: a start_thread held until its worktree is made, answered */
void yc_wt_settled(yc_thread *t, bool ready);   /* core.c: the worktree is ready (send the waiting message) or not */
void yc_config_keep(yc_thread *t);   /* G7, J59: its options in effect (config_now) become its next session's start */
void yc_config_now_clear(yc_thread *t);   /* J59: another agent now: the options the old one had in effect forgotten */
char *yc_want_get(const yc_thread *t, const char *id);   /* J59: a choice made before the session, left in want_config; NULL none */
char *yc_want_take(yc_thread *t, const char *id);   /* a choice made before the session, taken out of want_config; NULL none */
/* catalog.c (research/ycode-agent选择与能力探测.html 4) */
void yc_catalog_put(const char *agent, const char *models_json, const char *effort, const char *cli);   /* NULL: kept */
bool yc_catalog_has(const char *agent);
void yc_catalog_defaults(const char *agent, const char *model, const char *effort);   /* what it uses when none is chosen (Codex's config) */
char *yc_catalog_options(const char *agent, const char *model, const yc_thread *t, int64_t bot);   /* RK_AGENTOPTS' options, NULL none; bot: a draft in its home */
void yc_catalog_load(void);
void yc_catalog_flush(void);
void yc_catalog_probe_stale(bool force);   /* the agents with no catalog, or an old one (all: force) probed, one at a time */
struct ya_rpc;
void yc_catalog_probe_started(struct ya_rpc *r);  /* a driver's probe: its process, ended past the deadline */
void yc_catalog_probe_done(void);          /* a driver's probe ended, however it ended */
void yc_catalog_shutdown(void);
extern long yc_catalog_probes, yc_catalog_probe_fails;
void yc_prefs_set_agent(const char *agent);
char *yc_prefs_agent(void);                /* the agent of the person's last new thread (malloc'd), NULL none */
void yc_prefs_new_thread(yc_thread *t, const char *choices);   /* the person's draft sent: its agent and its choices */
void yc_prefs_pending(yc_thread *t, const char *id, const char *value);   /* the person picked it: kept once taken */
void yc_prefs_confirm(yc_thread *t, const char *config_json);   /* its agent reported: the picks it took are kept */
/* drivers: the options a session with these choices reports, malloc'd JSON; the probes (false: not started) */
/* literal: the model is named as init gave it, not turned back into an alias of the list (a provider profile points
 * every alias at its own first model, so "opus" would stand for it) */
void yc_agent_opts_load(void);                      /* agents.c, at start: each agent's options last reported (RK_AGENTOPTS) */
void yc_agent_opts_put(const char *agent, const char *config_json);
void yc_agent_opts_flush(void);   /* K6: the options changed since written, into the store (state.c's flush) */
const char *yc_agent_opts_of(const char *agent);   /* its options as last reported (configOptions JSON), NULL none */   /* what a session reported: kept, RK_AGENTOPTS invalidated */
void yc_agent_account(bool add, const char *base, const char *name, const char *home, bool instructions);
void yc_agent_instructions(const char *id);   /* CMD_AGENT_ACCOUNT i1 4 */   /* CMD_AGENT_ACCOUNT (accounts.c) */
void yc_agent_provider_save(const char *entry_json);
void yc_agent_entry_save(const char *entry_json);     /* CMD_AGENT_ACCOUNT's agent: a built-in's override, a custom ACP agent */   /* CMD_AGENT_ACCOUNT's provider (accounts.c) */
char *yc_agents_snapshot(void);                /* RK_AGENTS' input, on the loop: the catalog as text (agents.c) */
/* argv for spawning: [resolved exe, args..., NULL]; NULL when the command is not installed */
char **yc_agent_argv(const yc_agent *a, char **err);
/* the environment it starts in: the login shell's without a host session's variables (and, for a profile with its own
 * routing, its family's), its home and variables set, `extra` (NAME=value) on top. NULL and *err when a ${NAME} it uses
 * is not set. Free with yb_env_free_list */
char **yc_agent_env(const yc_agent *a, char **extra, char **err);
/* the same two for the account in home (NULL: the CLI's own folder), whatever a's is; command: for one of its commands,
 * not a session (isolate.h). For agent/isocheck.c, which asks before a folder may be used (yc_agent_env refuses then) */
char **yc_agent_argv_at(const yc_agent *a, const char *home, char **err);
char **yc_agent_env_at(const yc_agent *a, const char *home, bool command, char **extra, char **err);
/* a command of its CLI (login, usage): its program and own arguments, not its server's, then words; free with yc_argv_free.
 * Its environment; over: for yb_run, which adds it to the login shell's: what must not be there is set empty */
char **yc_agent_command(const yc_agent *a, const char *const *words, char **err);
char **yc_agent_command_env(const yc_agent *a, bool over, char **err);
char *yc_agent_expand(const char *raw, char **missing);
char *yc_key_hint(const char *key);              /* "••••abcd", or a ${NAME} as written; NULL none (malloc'd) */   /* ${NAME} from the login shell; NULL and *missing when unset */
/* providers.c: a provider's models (CMD_PROVIDER_MODELS, EV_PROVIDER_MODELS) */
void yc_provider_models(int64_t seq, const char *url, const char *key, const char *agent, const char *models_url);
void yc_provider_sweep(void);
int yc_api_get(const char *url, const char *key, char **out, size_t *body, char **err);   /* providers.c: on the pool (core/net's bridge) */
int yc_api_req(const char *url, const char *key, const char *method, const char *const *headers, const char *data,
               char **out, size_t *body, char **err);   /* the same with a method, its own headers, a body */
void yc_agent_auth(const char *agent, int op, const char *arg, const char *key);   /* CMD_AGENT_AUTH (login.c) */
char *yc_models_parse(const char *json, size_t len);   /* any API's list of models as [{value, name}], NULL none */
int yc_models_urls(const char *base, const char *models_url, char **out, int max);   /* where a list may be */
char *yc_agent_default_model(const yc_agent *a);   /* a provider's first model (malloc'd), NULL none */
char *yc_agent_start_model(const yc_agent *a, const char *config_json);   /* a provider's model to start on (malloc'd), NULL none */
int yc_agent_codex_args(const yc_agent *a, char **out, int max);   /* a provider's -c options for Codex (malloc'd each) */
char *yc_agent_models_option(const yc_agent *a, const char *current);   /* its models as a configOption (JSON), NULL none */
/* modelmeta.c / modelmeta_state.c: what a provider's models can do, from models.dev (https://models.dev/api.json),
 * cached under <data dir>/cache. The lookups are pure (modelmeta.h); the table in use is counted and touched on the
 * loop only. */
char *yc_meta_thought_option(const ya_meta *m, const ya_meta_provider *p, const char *model_id, const char *current);   /* its levels as a configOption, NULL none */
const char *yc_meta_levels_why(const ya_meta *m, const ya_meta_provider *p, const char *model_id);   /* why it has no levels, NULL none to say */
ya_meta *yc_meta_agent(const yc_agent *a, const ya_meta_provider **provider);   /* a profile's table and provider, counted; NULL nothing */
int yc_meta_window(const yc_agent *a, const char *model);   /* a profile's model's context window, 0 not told */
ya_meta *ya_meta_ref(void);          /* the table in use, counted */
void yc_meta_unref(ya_meta *m);
void yc_meta_stats_get(ya_meta_stats *out);
void yc_meta_start(void);            /* at start: the cache, and a fetch when there is none or it is a week old */
void yc_meta_refresh(void);          /* fetch it now */
ya_meta *ya_meta_ref(void);          /* the table in use, counted */
void yc_meta_unref(ya_meta *m);
void yc_meta_stats_get(ya_meta_stats *out);
void yc_meta_start(void);            /* at start: the cache, and a fetch when there is none or it is a week old */
void yc_meta_refresh(void);          /* fetch it now */

char *yc_agent_config_models(const yc_agent *a, const char *config_json);   /* a report with its models in, NULL as is */
const char *yc_agent_continuation(const yc_agent *a);   /* sessions of agents with the same one continue in each other */
void yc_argv_free(char **argv);

/* ---- jobs (thread pool) ---- */

void yc_job_git(int kind, int64_t project, int64_t root, const char *path, const char *message, const char *paths, int flags);   /* CMD_GIT_*: EV_GIT_DONE to the root */
void yc_job_git_cancel(const char *path);   /* CMD_GIT_CANCEL: a push, pull or fetch of that folder stopped */
void yc_job_stage(int64_t project, const char *repo, const char *path, const char *text);   /* CMD_GIT_STAGE */
/* Snapshots the thread's files as checkpoint `turn` (0 = before the first turn) in a hidden ref.
 * done runs on the core loop afterwards, also when the folder is not a git repository. */
void yc_job_checkpoint(yc_thread *t, int turn, void (*done)(int64_t thread, void *u), void *u);
/* The checkpoint after a turn, then what the turn changed (its two checkpoints compared): a turn that
 * changed files waits for review (yc_set_review) */
void yc_job_turn_end(yc_thread *t, int turn);
void yc_job_review(int64_t thread, int turn, int files, int added, int removed, int problems, const char *list);   /* a turn that changed files waits for review, unless another one started meanwhile */
char *yc_checkpoint_index(const char *path);           /* a folder's long-lived index; malloc'd; any thread */
void yc_job_restore(yc_thread *t, int turn);            /* put the files back to after turn `turn` */

/* ---- files (thread pool): saves and file operations; files, folders, marks, backups, the file index and searches are resources (res.h) ---- */

void yc_files_op(int64_t root, int op, const char *rel, const char *to);   /* CMD_FILE_OP */
void yc_files_picture(int64_t root, int seq, const char *md, char *png, size_t n);   /* CMD_PICTURE; png handed over */
int yc_picture_put(const char *root, const char *md, const char *data, size_t n, char **made);   /* its file written (worker; the unit test) */
void yc_files_fetch(int64_t root, int seq, const char *rel);   /* CMD_FETCH_FILE: EV_FETCHED */
void yc_search_replace(int64_t root, const char *query, const char *repl, const char *filters, int flags);   /* CMD_SEARCH_REPLACE */
void yc_backup_save(int64_t root, const char *rel, const char *text, uint32_t base_hash);   /* CMD_BACKUP_SAVE; NULL text removes it; base_hash: the disk text's it was made over, 0 unknown */
/* clients.c: where events go (proto/route.h) */
void yc_route(yc_msg *m);                  /* yc_emit's: to its recipients, or dropped */
uint32_t yc_route_to(const yc_msg *m);     /* its recipients: a bit per client */
uint32_t yc_clients_connected(void);
void yc_client_named(uint32_t id, const char *name);   /* at its hello */
char *yc_window_key(uint32_t id);          /* its window state's key in ui_state (malloc'd) */
void yc_route_only(uint32_t mask);
/* a core process; with_inproc: and a client in process (the tray, id 1, batch 11) */
bool yc_clients_listen(uv_loop_t *loop, const char *endpoint, const char *token, void (*gone)(void), bool with_inproc);
int yc_clients_count(void);                /* the connections that said hello (the windows; not the tray in process) */
bool yc_clients_inproc(void);              /* the resident process: the tray is a client for as long as the core runs */
void yc_clients_tick(void);                /* each second: the windows that do not answer (EV_CLIENTS) */
void yc_clients_raise(uint32_t from, const char *args);   /* CMD_RAISE */
void yc_clients_bye(void);                 /* CMD_QUIT from a client: EV_BYE to every client */
int yc_core_work(void);                    /* core.c: threads working and terminals running a program (0 none) */
void yc_core_retire(void);                 /* core.c: a client of another build: end once idle */
void yc_core_superseded(const char *current, bool take_over);   /* core.c: the build this machine is to run now, or a service waits: retire */
/* batch 9 (docs/design/remote/remote.md): remote clients (by CMD_BRIDGE), their grade, the hello's facts */
bool yc_client_remote(uint32_t id);        /* came by a bridge (SSH, the remote host's helper) */
const char *yc_client_name(uint32_t id);   /* its hello's name, "" none */
void yc_srv_load(void);                    /* ssh/servers.c (plan 22): the servers known, at start */
void yc_srv_free(void);
void yc_srv_shutdown(void);                /* quitting: their connections and questions ended */
void yc_srv_command(int op, const char *s1, const char *s2);   /* CMD_SRV */
void yc_srvfile_command(int op, const char *server, const char *path, const char *other, int id, bool over);   /* CMD_SRV_FILE (ssh/sshfile.c) */
void yc_srv_thread_gone(int64_t thread);   /* its jobs stopped; the records stay */
void yc_srv_project_gone(int64_t project); /* no server is for its agents any more */
void yc_sshask_answer(int seq, bool ok, const char *answer, bool remember);   /* CMD_SRV_ANSWER (ssh/sshask.c) */
void yc_srvlink_command(int client, int op, int seq, const char *s, int status);   /* CMD_SRV_LINK (ssh/srvlink.c) */
void yc_srvlink_client_gone(int client);
void yc_srvperm_answer(yc_thread *t, const char *token, const char *option);   /* a request of the core's own (ssh/srvperm.c) answered */
bool yc_srvperm_token(const char *token);
bool yc_task_token(const char *token);          /* agent/tasks.c's; with it: the answer */
void yc_task_answer(yc_thread *t, const char *token, const char *option);
char *yc_task_ask_text(const char *json);       /* tasktext.c: such a request in words, for a chat; NULL: not one */
static inline bool yc_core_token(const char *token) { return yc_srvperm_token(token) || yc_task_token(token); }   /* a request of the core's own, no agent's */
bool yc_srv_own_asked(yc_thread *t, yc_item *it);   /* SV11: an agent asks to run ssh to a known server by itself: refused (true) or a note */
void yc_srv_own_ran(yc_thread *t, const char *title, const char *input);   /* ... or runs it without asking: a note */
void yc_permission_refuse(yc_thread *t, int seq, const char *why);   /* core.c: its own "reject", the agent told why */
char *yc_srvtool_title(const char *title, const char *input);
char *yc_srvtool_output(const char *output);   /* its answer as Codex reports it ({"content": [{"text"}]}): the text; NULL as it is */
void yc_sshjob_turn_ended(yc_thread *t, bool stopped);
int yc_sshjob_running(void);
bool yc_srvtool_is(const char *name);
void yc_sshask_greet(uint32_t client);     /* the questions open, to a window that just came */
uint32_t yc_clients_full(void);            /* the bits of those that may change things (local, or remote and "full"), not the tray */
uint32_t yc_clients_local(void);           /* the bits of the clients connected that are on this machine */
void yc_envs_emit(void);                   /* remote/envs.c: EV_ENVS to this machine's windows */
void yc_envs_servers_changed(void);         /* plan 22 SV15: the servers' list changed: EV_ENVS again when an environment's server is named otherwise, or gone */
void yc_envs_command(int op, const char *s1, const char *s2, const char *s3);   /* CMD_ENV */
void yc_envs_ui_state(const char *id);     /* CMD_UI_STATE_GET */
void yc_envs_backup(int op, const char *id, const char *folder, const char *file, char *text, size_t n, uint32_t hash, bool remove);   /* CMD_ENV BACKUP / BACKUPS_GET (text owned) */
void yc_envs_cache(int op, const char *id, char *blob, size_t n);   /* CMD_ENV CACHE / CACHE_GET (blob owned from now on) */
int yc_devices_seen(const char *key, const char *name, const char *route, int scope);   /* remote/devices.c: 0 refused */
void yc_devices_gone(void);
void yc_devices_command(int op, const char *key, int scope);   /* CMD_DEVICE */
bool yc_clients_device_connected(const char *key);
void yc_clients_device_scope(const char *key, int scope);
void yc_clients_device_drop(const char *key);
int yc_clients_remote_count(void);
void yc_remote_host_command(int op, int port);   /* CMD_REMOTE */
void yc_remote_host_text(int op, const char *s1);   /* CMD_REMOTE SHARE, PLATFORM, CLAIM */
void yc_remote_host_relay(const char *node);       /* CMD_REMOTE RELAY: the account's relay node choice, to the helper (hostrun.c) */
void yc_remote_host_link(void);                     /* CMD_REMOTE LINK: this host to an account by the browser (remote/hostlink.c) */
void yc_remote_platform_fetch(const char *addr);    /* CMD_REMOTE FETCH: a platform by its address (remote/platfetch.c) */
void yc_hostbuild_cmd(const char *machine, bool give_up);   /* CMD_ENV HOSTBUILD (remote/hostbuild.c): EV_HOSTBUILD to the asker */
void yc_hostbuild_stats(unsigned long *downloads, unsigned long *cached, unsigned long *failures, int *running);
void yc_remote_direct_key_to(uint32_t client);      /* EV_DIRECT_KEY to a "full" device of the platform */
void yc_remote_rotate_key(void);                    /* a device revoked: a new direct key */
/* remote/tools.c: the files and the ports of this computer for a remote client. Built only with libyremote (YC_HAVE_TOOLS) */
void yc_tools_command(yc_msg *m);          /* CMD_TOOLS (its blob may be taken over) */
void yc_tools_client_gone(uint32_t client);
void yc_tools_client_lowered(uint32_t client);   /* it may only look from now on: its channels closed, told */
void yc_tools_stop(void);                  /* the core ending */
typedef struct { unsigned long starts, opened, refused, closed, paused; uint64_t in, out; size_t queue_peak; int running; } yc_tools_stats;
void yc_tools_get_stats(yc_tools_stats *s);
void yc_desk_init(void);                   /* remote/desk.c (plan 19): desk.json read, its agent started when allowed */
void yc_desk_stop(void);                   /* ... the core ending: asks refused, the agent's input closed */
void yc_desk_host_changed(void);           /* hostrun.c: remote on or off (the agent runs only while remote is on) */
void yc_desk_host_owned(bool owned);        /* hostrun.c: this computer in an account and online, or not: the desk node joins it */
void yc_desk_rekey(void);                  /* devices.c: a device revoked: a new desk key, every desktop session ended */
void yc_desk_open(uint32_t client, uint32_t seq, const char *key_hex, unsigned want, const char *who);   /* CMD_DESK_OPEN */
void yc_desk_command(int op, int64_t arg);  /* CMD_DESK: ALLOW (desk.json written, the agent started or ended), DROP */
bool yc_desk_running(void);
void yc_desk_counts(uint64_t *gives, uint64_t *refusals);
int yc_desk_viewers(void);
bool yc_remote_host_ask(const char *id, const char *json, const char *field, char *out, size_t cap);   /* hostrun.c, a pool thread's: the helper asked, waited for (20 s at most) */
void yc_remote_host_init(void);            /* remote/hostrun.c: a core of its own process: remote/host.json read, its helper started */
void yc_remote_host_apply(void);           /* ... read again (CMD_REMOTE): the helper started or ended to match */
void yc_remote_host_stop(void);            /* at quitting */
bool yc_remote_host_enabled(void);   /* remote on, as host.json says (in memory) */
bool yc_remote_host_running(void);         /* remote on: the core stays (not idle) */
const char *yc_remote_host_why(void);      /* given up on: the last exit, "" none */
int yc_client_scope(uint32_t id);          /* YC_SCOPE_* (proto/route.h): LOCAL for a local one */
void yc_client_set_caps(uint32_t id, uint64_t caps);   /* its hello's capability bits */
uint64_t yc_client_caps(uint32_t id);
const char *yc_build_number(void);         /* the version and commit: the same build on every platform */
char *yc_hello_about(uint32_t id);         /* EV_HELLO's s1, malloc'd */
void yc_clients_remote_stats(size_t *held, size_t *merged, size_t *closed);   /* remote clients' backlog: events held, merged away, clients closed */
double yc_clients_alone_for(void);         /* seconds the core had no client before the latest came, 0 none */
void yc_clients_stop(void);
void yc_core_accept(yc_msg *m);
bool yc_term_busy(void);                   /* termhost.c: a terminal runs a program (not only its shell): a core stays for it */            /* core.c: a command from a client, as one from the queue (held for the environment) */         /* nonzero: what is emitted goes to these alone (a greeting), 0 back to normal */
void yc_greet(uint32_t client, const char *name);   /* core.c: everything a client shows, then EV_HELLO */
yc_thread *yc_new_thread(int64_t project, const char *agent, bool worktree, const char *prompt, int64_t origin, const char *choices,
                         const char *wt_opts);   /* core.c: made by the core (mcp.c) */
/* plan 30 (core.c): the conversation that does an item of a list (lead/push.c), made and said nothing to yet, sent out by keeper (NULL nobody); NULL: no
 * such project. Then what is said to it: card YC_CARD_TASK or _MORE from the main conversation, NULL the person's own words */
yc_thread *yc_work_thread(int64_t project, const char *agent, const char *choices, bool worktree, const char *wt_opts, const char *title, yc_thread *keeper, int64_t item);
void yc_work_say(yc_thread *t, const char *text, const char *card);
void yc_thread_handed(yc_thread *t, int64_t keeper, int64_t item);   /* a conversation of the person's is an item now, and goes on with it: sent out by keeper from now on */
void yc_thread_theirs(yc_thread *t);               /* ... and theirs again: nothing is left to be done of it (lead/works.c) */
void yc_limit_off(yc_thread *t);                   /* its turn that hit a usage limit does not go on by itself when that resets */
bool yc_limit_net(const yc_thread *t);             /* what it waits for is no limit: its connection was lost, it is tried again (limit_until) */
bool yc_thread_can_dispatch(const yc_thread *t);   /* it can send others out, and keep a list: not one that was sent out itself, one whose agent takes no tools of ycode's */
/* handoff.c: the first message to an agent taking a thread over: the conversation so far, then message */
typedef struct {
    int after;              /* back to an agent: only what came after this item's seq; 0 all */
    const char *from;       /* the agent it was, for the preamble; NULL "another agent" */
    const char *message;    /* the person's new message, last */
    size_t budget;          /* the conversation's bytes (yc_handoff_budget); 0 the default */
    int64_t thread_id;      /* named for read_thread when items were left out; 0 not */
    bool restart;           /* G28: the conversation taken back and begun again in a new session (the same agent, worded so) */
    int omitted;            /* out: items left out */
} yc_handoff_opts;
char *yc_handoff_make(const yc_item *items, int n, yc_handoff_opts *o);
/* the same of another conversation (thread), as the last part of a message that says what is to be done: that it is context, what was done, what was said.
 * malloc'd; NULL: nothing was said in it. budget: as above */
char *yc_handoff_told(const yc_item *items, int n, size_t budget, int64_t thread);
void yc_emit_checkpoints(yc_thread *t);
void yc_reveal_later(const char *path);
char *yc_backup_serial(const char *folder, const char *rel);   /* backup.c: its saves' serial key (RK_BACKUP waits behind them) */   /* core.c: a folder in the file manager, from the pool */   /* EV_CHECKPOINTS: turns, YC_REVERT_* bits, handoff_turn (core.c) */
char *yc_handoff_text(const yc_item *items, int n, int after, const char *from, const char *message);   /* after: 0 all; the default budget */
size_t yc_handoff_budget(int window_tokens, size_t message);   /* G25: min(64 KB, 30% of the window less the message); 16 KB unknown (0) */
char *yc_handoff_page(const yc_item *items, int n, int before, size_t budget);   /* read_thread: the items before seq `before` (0 all) */
char *yc_handoff_item(const yc_item *it, size_t offset);   /* read_thread: one item whole, 4000 bytes from offset */
int yc_fence_len(const char *s, size_t n, char mark, int least);
/* what others said, fenced for an agent: a line of '<' before it, one of '>' after it, each longer than any run of either mark in it. A run past
 * YC_FENCE_RUN is cut to that in s itself, *n less then (such a line is a ruler, not words): so a fence has an end */
#define YC_FENCE_RUN 60
typedef struct { char open[YC_FENCE_RUN + 2], close[YC_FENCE_RUN + 2]; } yc_fences;
void yc_fence_text(char *s, size_t *n, yc_fences *f);
char *yc_thread_markdown(const char *title, const char *agent, const yc_item *items, int n);   /* handoff.c (F9): whole, as Markdown */   /* G27: one more than the longest run of mark in s, at least least */
char *yc_res_imports(const char *root, yc_rkey key, const char *extra, size_t *n, char **err);   /* import_scan.c: RK_IMPORTS */
char *yc_res_perms(const char *root, yc_rkey key, const char *extra, size_t *n, char **err);     /* fs/perms.c: RK_PERMS */
char *yc_import_known_sessions(void);    /* the loop's: "agent \t session \t thread" a line each, RK_IMPORTS' extra */
void yc_import_thread(const char *path, const char *agent, const char *cwd, const char *session);   /* CMD_IMPORT_THREAD */
void yc_attach_image(int64_t thread, int64_t project, int seq, char *png, size_t n, int kind, const char *name);   /* CMD_ATTACH_IMAGE (kind its i1, name its s1): owned; EV_ATTACHED */
void yc_attach_sweep(void);                                                            /* at start: pictures past their days go */
char *yc_backup_read(const char *folder, const char *rel, const char *old_ids, size_t max, char mark[9]);   /* any thread; NULL none; mark: see backup.c */
char *yc_backup_old_ids(const char *folder);   /* on the loop: the folder's threads (their backups before 2026-11-26), NULL none */
void yc_files_shutdown(void);                         /* on quit */
void yc_files_save(int64_t root, const char *rel, const char *data, size_t n);   /* CMD_SAVE_FILE */

/* ---- terminal ---- */

/* the shells belong to a root (a project's folder or a worktree), not a thread: CMD_TERM_* carry the root in `thread` */
/* a shell in that slot, or (one runs there already) the asking client attached to it from offset `from` (what it holds) */
void yc_term_open(int64_t root, int slot, int cols, int rows, int gen, uint64_t from, const char *command, const char *cwd, const char *env,
                  const char *run, int64_t at);   /* at: another root of the project it starts in (an attached worktree), 0 its own; run: a run configuration's name (RK_TERMS), NULL a shell */
void yc_term_detach(int64_t root, int slot);   /* CMD_TERM_DETACH: the asking client stops getting its output */
void yc_term_client_gone(int client);          /* a client's connection closed: its terminals read on without it */
void yc_term_run_configs(int64_t root);   /* CMD_RUN_CONFIGS: to edit them */
void yc_term_input(int64_t root, int slot, const char *data, size_t len, bool reply);
void yc_term_ack(int64_t root, int slot, int gen, uint64_t upto);   /* CMD_TERM_ACK: the UI took the output up to upto */
void yc_term_resize(int64_t root, int slot, int cols, int rows, bool take);   /* take: the client claims the PTY's size */
void yc_term_close(int64_t root, int slot);   /* -1: every one */
void yc_term_folder_made(int64_t root, bool ok);   /* worktree.c: a folder being made is there (ok) or will not be: waiting shells start, or are told why */
void yc_term_reclaim(void);                   /* the shells of folders no project or thread is on any more end */
void yc_term_close_all(void);                 /* at quit */
int yc_term_hosts(void);                      /* roots with shells now */

/* ---- attachments ---- */

/* a prompt's files JSON into f (its arrays allocated, f's old ones not freed): each element a path, or {"path", "label"} (a
 * picture's placeholder in the text); NULL or broken JSON: none */
void yc_files_parse(const char *json, yc_files *f);
/* the image's bytes as base64, or NULL when it is not an image or too large */
char *yc_image_base64(const char *path);

/* ---- JSON helpers ---- */


#endif
