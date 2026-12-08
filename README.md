# ycode

A native desktop app for coding agents, in C99 on [CUI](third_party/cui). Layout and ideas follow T3 Code: projects and threads on the left, the conversation and composer in the middle, files and changes beside it, a terminal below.

## What it does

- **Agents you already have.** Claude Code (its stream-json protocol) and Codex (`codex app-server`) natively; any ACP agent (`omp acp`, `opencode acp`, `gemini --acp`, `cursor-agent acp`, ...) through ACP. Only installed CLIs are used, with their own login. Several accounts or providers per agent are profiles; API keys stay in the data directory, never on a command line. ycode gives the agents an MCP server of its own (other threads' tools).
- **Threads.** Streaming answers, thinking, tool calls, plans, permission prompts, the agent's own modes and models, queued messages, stop. Threads are saved, resumed after a restart and found again by their words (full-text search). Long threads stay fast: only what is near the view is built. Export a thread as Markdown.
- **Your files.** Every turn is checkpointed in a hidden git ref: see what each turn changed, annotate the diff and send the notes to the agent, commit and push. Agents that can rewind (Claude Code, Codex) can revert to before any message. A thread can work in its own git worktree: a project's setup command runs there first, its changes come back to your branch, and Settings > Storage keeps the worktrees and their disk use in view.
- **Editor.** Tabs and split panes, syntax colors in 67 languages (a lexer translated from [Winc](https://github.com/DEEIX-AI/Winc)'s winc-syntax, tested token for token against it), folding, bookmarks, formatting with the installed formatter, go to definition and usages within a project, rename within a block, Markdown and Mermaid previews, CSV tables, large files read only where they are shown. No language server: in-file checks (brackets, JSON, YAML, TOML, duplicate definitions, links and imports to nowhere) and the installed parsers (ruff, node, shellcheck, gofmt) mark problems, and after each turn the problems the agent introduced are listed with "let the agent fix them".
- **Git.** Changes, staging, branches, history and a commit's patch, merge conflicts resolved one by one or handed to the agent.
- **Terminal.** A panel of real shells (libghostty-vt) with Kitty keyboard and images; run configurations from `package.json`, `Makefile`, `.ycode/run.json`, confirmed before they first run.
- **Bots.** Agents with a folder and an `AGENTS.md` of their own, run on a schedule (cron) by a small tray program that stays when the window is closed.
- **Yours to set.** Light and dark themes, your own themes from a file, rebindable shortcuts, English and Chinese.

Default shortcuts (macOS; Ctrl on the others): Cmd+N new thread, Cmd+P go to file, Shift+Cmd+P commands, Shift+Cmd+F find in files, Cmd+D changes, Cmd+J terminal, Cmd+, settings. Settings > Shortcuts lists and changes them all.

## Build

```sh
./tools/build-libghostty-vt.sh            # once: vendors the terminal library (needs tools/zig-*-0.17.*)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON
cmake --build build -j8
./build/ycode
```

Packages (what goes in them: `packaging/packaging.cmake`):

- macOS: `tools/package-macos.sh` builds `build-release/ycode.app`; with `--dmg` (`make dmg`) also `ycode-<version>-macos-arm64.dmg`. Ad hoc signed; set `YCODE_SIGN_ID` and `YCODE_NOTARY_PROFILE` to sign with a Developer ID and notarize.
- Windows: `make windows` (`tools/package-windows.sh` on macOS/Linux with MinGW-w64 + NSIS, or `tools/package-windows.ps1` on Windows with Visual Studio, CMake, NSIS 3.08+) builds `build-release-win/ycode-<version>-windows-x64-setup.exe`, a per-user installer (no administrator), and a `.zip`. `YCODE_SIGN_CERT` signs them with signtool on Windows.
- Linux: `tools/package-linux.sh` (`make linux`) builds `.deb`, `.rpm` and `.tar.gz` in `build-linux-x64/`, in Docker (glibc 2.28) when not run on Linux; `--arch arm64` for ARM.

Linux runs (the packages install and pass a self-test on Debian 12 and Fedora 41, arm64). Windows compiles (`tools/check-cross.sh` checks it with Zig) but has not been run yet.

Data lives in `~/.ycode` on every platform; set `YCODE_DATA_DIR` to use another directory. New git worktrees go in the project's `.worktrees` folder (kept out of git by `.git/info/exclude`) unless a worktrees folder is set in the settings.

Characters the built-in fonts lack come from your system's fonts, looked up per character as they turn up (CoreText, the Windows font folder, fontconfig). Chinese is set up at start, chosen by your language (Simplified, Traditional or Hong Kong): PingFang, Hiragino Sans GB or STHeiti on macOS, Microsoft YaHei or JhengHei on Windows, whatever fontconfig ranks first for Chinese on Linux (Noto Sans CJK or WenQuanYi when fontconfig is missing). To pick one yourself, set `YCODE_CJK_FONT=<font file>` and optionally `YCODE_CJK_FACE=<PostScript name or index>` for a face in a `.ttc`.

## Tests

```sh
tests/run.sh          # unit tests, then every self-test scenario against a scripted mock agent (15 to 20 minutes; ONLY=<groups> for some)
tools/fuzz.sh 60      # 60 s per fuzz target (needs brew install llvm); tools/fuzz.sh replay runs only the seeds
```

The self test drives the real UI and writes screenshots: `YCODE_SELFTEST=<git repo> YCODE_DATA_DIR=<tmp> YCODE_SHOT_DIR=<tmp> ./build/ycode`. Options: `YCODE_AGENT=<id>`, `YCODE_PROMPT`, `YCODE_SELFTEST_REUSE`, `YCODE_SELFTEST_CANCEL=<s>`, `YCODE_SELFTEST_REVERT=<turn>`, `YCODE_SELFTEST_WORKTREE`, `YCODE_SELFTEST_COMMIT`, `YCODE_SELFTEST_FILE=<path>`, `YCODE_SELFTEST_FILE_LINE=<n>`, `YCODE_SELFTEST_TERM`, `YCODE_SELFTEST_TERM_CMD`, `YCODE_SELFTEST_MENTION=<query>`, `YCODE_DARK`. With `YCODE_AGENT=claude-code`, `codex-cli` or `omp` it uses a real agent and your quota.

## Layout

`src/` is layered; each layer includes only the ones above it in this list (`tools/check-deps.sh` checks):

```
base/     strings, buffers, paths
text/     document text, undo, matching, regular expressions      (pure: no threads, no files)
syntax/   the lexer, symbols, scopes, go to definition            (pure)
proto/    everything between the core and the UI: messages, queues, the link
os/       all that differs per platform (processes, PTYs, trash, waking the UI, fonts, mapping files)
core/     the core (server side): state, SQLite, agent/, git/, fs/, term/      never includes ui/
ui/       the UI (client side): model, kit/, look/, views/, editor/, term/, test/   never includes core/
```

See `CLAUDE.md` for the decisions and the constraints, and the tables at the top of `src/core/core_internal.h` and `src/ui/ui_internal.h` for what each file does.

## Acknowledgements

ycode learned from these projects. Their designs are credited here once instead of throughout `docs/`.

- [T3 Code](https://github.com/pingdotgg/t3code): the layout, the vocabulary (environment, project, thread, turn, session, checkpoint), and how providers and checkpoints work. Design only; no code is reused.
- [Orca](https://github.com/stablyai/orca) and [Cindy](https://github.com/makecindy/cindy): how they handle worktrees, bots and their memory, roles, skills, MCP servers and handing work between agents. Read for design only, not run, and no code is reused.
- [Winc](https://github.com/DEEIX-AI/Winc): the editor, the syntax highlighter and much of the look, translated into C from the Apache-2.0 version at `ad6d8bf` (2026-11-24) and earlier. Winc is GPL-3.0-or-later from 0.2.0 (2026-11-28), and nothing is taken from that version on. `NOTICE` lists every translated file.

## License

ycode is licensed under the [Apache License 2.0](LICENSE). `NOTICE` credits the code translated from Winc, and `THIRD-PARTY-LICENSES.txt` holds the licenses of the libraries, fonts and icons built into it. Every package installs all three.
