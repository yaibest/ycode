<div align="center">

<img src="packaging/icons/png/128.png" width="96" alt="ycode">

# YCode

**Every coding agent you have. One native window.**

ycode drives the Claude Code, Codex and ACP agents you've already installed and signed in to.<br>
Threads, diffs, an editor, a terminal, git and a checkpoint for every turn, all in one native app, a 6 MB download.

**English** · [简体中文](README.zh-CN.md)

[Features](#features) · [Agents](#agents) · [Platforms](#platforms) · [Build](#build-from-source) · [Development](#development) · [License](#license)

<br>

<img src="docs/images/readme/turn-diff.en.jpg" alt="A thread beside the diff of its turn" width="100%">

</div>

## Why ycode

- **Your agents, not ours.** ycode starts the agent CLIs already on your machine and lets them handle their own sign-in. Using it on your own machine takes no ycode account, there is no proxy in between, and it never touches your OAuth credentials.
- **See, annotate and rewind every turn.** Each turn gets a checkpoint in a hidden git ref. You can see exactly what the agent changed, leave notes on the diff for it, or go back to before any message.
- **Many agents, many projects, all at once.** The project Dock shows which project is running, waiting for you, failed or ready for review, so you can tell at a glance.
- **Native and small.** Written in plain C99 on [CUI](third_party/cui). The download is 6 MB, it starts cold in about 200 ms, and a 10,000-entry thread opens in 34 ms. Measured in [`docs/testing.md`](docs/testing.md).
- **Your stuff stays local.** Projects, threads and keys stay in `~/.ycode`, with no cloud service and no telemetry. Only if you want to reach your computer from another network is there a [platform](https://github.com/yaibest/ycode-platform) to connect through: optional, open source, and yours to host, or use [the one we run](https://ycc.yai.best/). It sees accounts, computer numbers, IP addresses, connection times and byte counts. It never sees the content, the session keys, the pairing passwords or the share codes: sessions are end-to-end encrypted. The code is open (Apache-2.0).

## Features

<table>
<tr>
<td width="50%" valign="top">

### Know who's waiting for you

Each project has a tile in the Dock with its status color: running, waiting for you, error, ready for review. Hover over a tile to see its threads. Click one that's waiting and the approval card is right there.

</td>
<td width="50%"><img src="docs/images/readme/dock-waiting.en.jpg" alt="Project Dock with a thread waiting for approval"></td>
</tr>
<tr>
<td width="50%"><img src="docs/images/readme/annotate.en.jpg" alt="Annotating a diff and sending the notes to the agent"></td>
<td width="50%" valign="top">

### Review like a pull request

Open a turn's changes and comment on any line. "Send to agent" sends the notes back to the agent as its next task. When you're happy, commit and push. You can also let the agent write the commit message.

</td>
</tr>
<tr>
<td width="50%" valign="top">

### A real editor next to the chat

Tabs and split panes. Syntax colors for 67 languages, folding, bookmarks, Markdown and Mermaid previews, CSV tables, and huge files read only where they're shown. Problems the agent introduced in a turn get listed with "let the agent fix them".

</td>
<td width="50%"><img src="docs/images/readme/layout-a.en.jpg" alt="IDE layout: file tree, editor and threads"></td>
</tr>
</table>

<details>
<summary><b>Everything else</b></summary>

- **Threads.** Streaming answers, thinking, tool calls, plans and permission prompts, plus the agent's own modes and models. You can queue messages or cut in while a turn runs, and stop it. Threads are saved, picked up again after a restart, and searchable by their words. Long threads stay fast because only what's near the view gets built. Replies can be translated, and a thread can be exported as Markdown.
- **Checkpoints and worktrees.** Agents that can rewind (Claude Code, Codex) can revert to before any message. A thread can work in its own git worktree: the project's setup command runs there first, and the changes come back to your branch.
- **Git.** Changes, staging, branches, history and a commit's patch. Merge conflicts can be resolved one at a time or handed to the agent.
- **Terminal.** A panel of real shells (libghostty-vt) with the Kitty keyboard protocol and images. Run configurations come from `package.json`, `Makefile` and `.ycode/run.json`, and each one is confirmed before its first run.
- **Code checks without a language server.** In-file checks (brackets, JSON, YAML, TOML, duplicate definitions, dead links and imports) and the parsers you already have installed (ruff, node, shellcheck, gofmt). Go to definition and usages within a project. Formatting uses your installed formatter.
- **Bots.** Agents with their own folder and `AGENTS.md`, run on a cron schedule by a small tray program that keeps going when the window is closed.
- **Remote.** Open another computer's projects and threads in the same window: over SSH, directly on the same network, or through a platform, where the computer you connect to signs in to an account. Through a platform the two computers connect directly when a path can be punched, and go over its relay otherwise.
- **Remote desktop.** Connected to a Mac or a Windows computer directly or through a platform (not over SSH), you can see and control its screen inside YCode. It's off until you allow it on that computer.
- **Usage.** Token use and cost per day, model and project, read from the agents' own session logs, plus the plan quota where the agent reports it.
- **MCP for agents.** ycode gives agents an MCP server of its own, so one thread can read, start and message other threads.
- **Layouts.** IDE (file tree and editor first), thread page (conversation first) and workbench. Switch any time.
- **Yours to set.** Light and dark themes, plus your own themes from a file. Rebindable shortcuts. English and Chinese.

<p align="center"><img src="docs/images/readme/themes-wall.en.jpg" alt="Six themes" width="90%"></p>

</details>

## Agents

ycode only drives CLIs that **you installed and signed in to yourself, unmodified**. If an agent needs Node, it's enabled only when Node and the CLI are both found on your machine.

| Agent | How ycode talks to it |
|---|---|
| Claude Code | `claude` (stream-json) |
| Codex | `codex app-server` |
| Antigravity, OpenCode, Cursor, GitHub Copilot, Qwen Code, Goose, OMP | [ACP](https://agentclientprotocol.com) |
| Any other ACP agent | ACP, with the command you give |

You can add several accounts or providers for one agent as **profiles**, for example a second subscription or a third-party API endpoint. API keys go in `~/.ycode/agents.json` (mode 0600) and reach the agent only through its environment. They never appear on a command line, in the database or in logs.

ycode only offers the permission modes an agent actually supports. Auto-answering approvals is a setting of yours, and ycode doesn't present it as one of the agent's modes.

## Platforms

| | Requirements | Status |
|---|---|---|
| macOS | 11 or later, Apple Silicon | Main platform |
| Windows | 10 or later, x64. Installs per user, no administrator needed | Preview. The last full self-test run (2026-12-11): 350 passed, 0 failed, 13 skipped |
| Linux | glibc 2.28 or later, x64 and arm64 | Preview. Packages install and pass a self-test on Debian 12 and Fedora 41 |

Data lives in `~/.ycode` on every platform. Set `YCODE_DATA_DIR` to use another directory.

## Build from source

```sh
git submodule update --init               # once: CUI and the other libraries of our own
./tools/build-libghostty-vt.sh            # once: vendors the terminal library (needs tools/zig-*-0.17.*)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON
cmake --build build -j8
./build/ycode
```

The debug build with ASan is about five times slower. For daily use, build a release package:

| Platform | Command | Output |
|---|---|---|
| macOS | `tools/package-macos.sh`, add `--dmg` for a disk image (`make dmg`) | `build-release/dist/YCode.app`, `ycode-<version>-macos-arm64.dmg` |
| Windows | `make windows`: `tools/package-windows.sh` (MinGW-w64 + NSIS, on macOS/Linux) or `tools/package-windows.ps1` (Visual Studio, CMake, NSIS 3.08+) | `build-release-win/ycode-<version>-windows-x64-setup.exe` and a `.zip` |
| Linux | `tools/package-linux.sh` (`make linux`), runs in Docker (glibc 2.28) when not on Linux, `--arch arm64` for ARM | `.deb`, `.rpm`, `.tar.gz` in `build-linux-x64/` |

Signing: `YCODE_SIGN_ID` and `YCODE_NOTARY_PROFILE` sign the macOS app with a Developer ID and notarize it (ad hoc signing otherwise). `YCODE_SIGN_CERT` signs the Windows packages with signtool. The contents of each package are listed in [`packaging/packaging.cmake`](packaging/packaging.cmake).

<details>
<summary><b>Fonts and worktrees</b></summary>

Characters the built-in fonts don't have come from your system's fonts, looked up one character at a time as they show up (CoreText, the Windows font folder, fontconfig). Chinese is set up at start based on your language (Simplified, Traditional or Hong Kong): PingFang, Hiragino Sans GB or STHeiti on macOS; Microsoft YaHei or JhengHei on Windows; whatever fontconfig ranks first on Linux. To choose one yourself, set `YCODE_CJK_FONT=<font file>`. For one face in a `.ttc`, also set `YCODE_CJK_FACE=<PostScript name or index>`.

New git worktrees go in the project's `.worktrees` folder, kept out of git by `.git/info/exclude`. You can set a different folder in Settings. Settings > Storage shows the worktrees and how much disk they use.

</details>

Default shortcuts (macOS; Ctrl on the others): <kbd>⌘N</kbd> new thread, <kbd>⌘P</kbd> go to file, <kbd>⇧⌘P</kbd> commands, <kbd>⇧⌘F</kbd> find in files, <kbd>⌘D</kbd> changes, <kbd>⌘J</kbd> terminal, <kbd>⌘,</kbd> settings. Settings > Shortcuts lists them all and lets you change them.

## Development

```sh
tests/run.sh          # unit tests, then every self-test scenario against a scripted mock agent (15–20 min; ONLY=<groups> for some)
tools/fuzz.sh 60      # 60 s per fuzz target (needs brew install llvm); tools/fuzz.sh replay runs only the seeds
tests/bench.sh        # performance budgets: start, memory, scroll, typing, long threads, big files
```

The self-test drives the real UI and saves screenshots:
`YCODE_SELFTEST=<git repo> YCODE_DATA_DIR=<tmp> YCODE_SHOT_DIR=<tmp> ./build/ycode`.
It uses a mock agent unless you set `YCODE_AGENT=claude-code`, `codex-cli` or `omp`, which use a real agent and your quota. [`docs/testing.md`](docs/testing.md) has the full list of options, budgets and measurements.

The screenshots in this README and on the website are generated rather than captured by hand: [`tools/site/media.sh`](tools/site/media.sh) builds a demo environment and runs scripted scenes in a recording mode (see [`docs/site-media.md`](docs/site-media.md)).

### How it's put together

The core runs as its own process (`ycode --core`). It owns all state (projects, threads, checkpoints, the agent catalog) and drives the agents. The window is a client: it gets data as versioned resources and sends commands back, and the two only ever exchange serializable messages. The core can also keep running bots after the window is closed.

The code is layered. Each layer can include only the layers above it in this list, which `tools/check-deps.sh` checks. The first four are [ybase](https://github.com/yaibest/ybase), a library of its own in `third_party/ybase/src/`; the rest are in `src/`:

```
base/     strings, buffers, paths
text/     document text, undo, matching, regular expressions      (pure: no threads, no files)
syntax/   the lexer, symbols, scopes, go to definition            (pure)
os/       everything that differs by platform (processes, PTYs, trash, waking the UI, fonts, mapping files)
proto/    everything between the core and the UI: messages, queues, the link
core/     the core (server side): state, SQLite, agent/, git/, fs/, term/      never includes client/ or ui/
client/   what the window and the phone apps share: remote connections, copies of resources   never includes core/ or ui/
desk/     the remote desktop's process on the computer being viewed   never includes core/, client/ or ui/
ui/       the UI (client side): model, look/, layout/, views/, editor/, term/, test/   never includes core/
```

Third-party code is vendored C under permissive licenses: libuv, yyjson, SQLite, zstd, libnpf (remote connections), and libghostty-vt as a prebuilt static library with a C ABI. [`CLAUDE.md`](CLAUDE.md) has the rules and constraints every change follows. [`docs/`](docs) explains how each part works. The tables at the top of `src/core/core_internal.h` and `src/ui/ui_internal.h` say what each file does.

## Acknowledgements

ycode learned from these projects. Their designs are credited here once instead of throughout `docs/`.

- [T3 Code](https://github.com/pingdotgg/t3code): the layout, the vocabulary (environment, project, thread, turn, session, checkpoint), and how providers and checkpoints work. Design only; no code is reused.
- [Orca](https://github.com/stablyai/orca) and [Cindy](https://github.com/makecindy/cindy): how they handle worktrees, bots and their memory, roles, skills, MCP servers and handing work between agents. Read for design only, not run, and no code is reused.
- [Winc](https://github.com/DEEIX-AI/Winc): the editor, the syntax highlighter and much of the look, translated into C from the Apache-2.0 version at `ad6d8bf` (2026-11-24) and earlier. Winc is GPL-3.0-or-later from 0.2.0 (2026-11-28), and nothing is taken from that version on. `NOTICE` lists every translated file.

Claude Code, Codex, Cursor and the other agents named here are trademarks of their respective owners. ycode isn't affiliated with or endorsed by any of them.

## License

ycode is licensed under the [Apache License 2.0](LICENSE). [`NOTICE`](NOTICE) credits the code translated from Winc, and [`THIRD-PARTY-LICENSES.txt`](THIRD-PARTY-LICENSES.txt) contains the licenses of the libraries, fonts and icons built into it. Every package installs all three.
