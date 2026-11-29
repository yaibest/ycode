# ycode

A native desktop app for coding agents, in C99 on [CUI](third_party/cui). Layout and ideas follow T3 Code: projects and threads on the left, the conversation and composer in the middle, changes and files on the right, a terminal below. The release build is a 3.9 MB app.

## What it does

- **Agents you already have.** Claude Code (its stream-json protocol) and Codex (`codex app-server`) natively; any ACP agent (`omp acp`, `opencode acp`, `gemini --acp`, `cursor-agent acp`, `claude-agent-acp`, ...) through ACP v1. Only installed CLIs are used, with their own login. Add your own commands in `agents.json` in the data directory:

  ```json
  [{"id": "mine", "name": "My agent", "command": "/path/to/agent", "args": ["--acp"], "driver": "acp"}]
  ```
- **Threads.** Streaming answers, thinking, tool calls, plans, permission prompts, the agent's own modes and models, stop. Threads are saved and their sessions resumed after a restart. Long threads stay fast: only what is near the view is built.
- **Your files.** Every turn is checkpointed in a hidden git ref. See what each turn changed, or the whole working tree, then commit and push. Agents that can rewind their conversation (Claude Code, Codex) can revert to before any message: files and conversation together. A thread can work in its own git worktree.
- **Syntax colors** in 67 languages for previews, diffs and the code blocks of answers: a line-by-line lexer translated from [Winc](https://github.com/DEEIX-AI/Winc)'s winc-syntax, tested token for token against Winc itself.
- **Composer.** `@` mentions files of the project; attach files and images with the + button or by dropping them on the window.
- **Files panel.** The project tree, with previews of source (changed lines marked), rendered Markdown, JSON and images. Text files over 1 MB open in a line viewer that reads only what is on screen, with Go to line.
- **Terminal.** A real shell per thread (libghostty-vt), Cmd+J, with Kitty keyboard and images (decoded with Wuffs, which is made for untrusted input).
- **Text selection.** Drag over any answer to select it, Cmd+C copies; double click a word, triple click a paragraph.

Shortcuts: Cmd+N new thread, Cmd+D changes, Cmd+E files, Cmd+J terminal.

## Build

```sh
./tools/build-libghostty-vt.sh            # once: vendors the terminal library (needs tools/zig-*-0.17.*)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON
cmake --build build -j8
./build/ycode
```

Packages (what goes in them: `packaging/packaging.cmake`):

- macOS: `tools/package-macos.sh` builds `build-release/ycode.app`; with `--dmg` (`make dmg`) also `ycode-<version>-macos-arm64.dmg`. Ad hoc signed; set `YCODE_SIGN_ID` and `YCODE_NOTARY_PROFILE` to sign with a Developer ID and notarize.
- Windows: `tools/package-windows.ps1` (Visual Studio, CMake, NSIS 3.08+) builds `build-release-win/ycode-<version>-windows-x64-setup.exe`, a per-user installer (no administrator), and a `.zip`. `YCODE_SIGN_CERT` signs them with signtool.
- Linux: `tools/package-linux.sh` (`make linux`) builds `.deb`, `.rpm` and `.tar.gz` in `build-linux-x64/`, in Docker (glibc 2.28) when not run on Linux; `--arch arm64` for ARM.

Linux runs (the packages install and pass a self-test on Debian 12 and Fedora 41, arm64). Windows compiles (`tools/check-cross.sh` checks it with Zig) but has not been run yet.

Data lives in `~/Library/Application Support/ycode` (macOS) or `~/.local/share/ycode`; set `YCODE_DATA_DIR` to use another directory.

Characters the built-in fonts lack come from your system's fonts, looked up per character as they turn up (CoreText, the Windows font folder, fontconfig). Chinese is set up at start, chosen by your language (Simplified, Traditional or Hong Kong): PingFang, Hiragino Sans GB or STHeiti on macOS, Microsoft YaHei or JhengHei on Windows, whatever fontconfig ranks first for Chinese on Linux (Noto Sans CJK or WenQuanYi when fontconfig is missing). To pick one yourself, set `YCODE_CJK_FONT=<font file>` and optionally `YCODE_CJK_FACE=<PostScript name or index>` for a face in a `.ttc`.

## Tests

```sh
tests/run.sh          # unit tests, then every self-test scenario against a scripted mock agent, about a minute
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
