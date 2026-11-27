# ycode

用 CUI 做的原生 agent 桌面应用：一个 t3code 式的 coding agent 控制台。它以子进程方式驱动本机已安装的 agent CLI（Claude Code、Codex、OpenCode、Cursor 等），提供会话、diff、文件预览、终端、git worktree 和 checkpoint。

## 语言与依赖

- **我们自己写的代码全部用纯 C（C99，与 CUI 一致）**，core 和 UI 都是。平台层只在系统要求时用 Objective-C（`.m`），做法同 CUI。不使用 Rust、Go、C++，也不捆绑 Node。如果某部分看起来非用别的语言不可，先停下来问用户。
- 第三方依赖只用宽松许可证（MIT、BSD、zlib、Apache-2.0、公有领域）的 C 库，以源码形式 vendored，用 CMake 构建。依赖可以按它自己要求的 C 标准编译：libuv 需要 C11，就把它设成独立的 C11 目标；我们的代码保持 C99。
- **唯一例外是 libghostty-vt。** 这个库用 Zig 写成，但对外是稳定的 C ABI。在 CI 里用固定版本的 Zig 为每个平台编译成静态库，然后 vendored 头文件和 `.a`/`.lib`。我们只通过 C 头文件调用它；日常开发和应用构建都不需要 Zig，也不写 Zig 代码。
- 当前选型：

| 用途 | 选择 |
|---|---|
| 事件循环、管道、定时器、子进程（POSIX） | libuv（MIT，C11）。Tier 1 平台：Windows 10+（VS2017+）、macOS 11+、Linux（内核 4.18+、glibc 2.28+）。因此 Windows 最低版本为 10 |
| PTY | 自己写一层：POSIX 用 `forkpty`/`openpty`；Windows 用 ConPTY（`CreatePseudoConsole`，需要 Win10 1809+），用 `CreateProcessW` 加 `PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE` 启动。libuv 不支持 PTY，`uv_spawn` 也不能挂接伪控制台 |
| JSON | yyjson（MIT，C89）。逐行的 JSON-RPC 用 `YYJSON_READ_STOP_WHEN_DONE` 解析 |
| 持久化 | SQLite amalgamation，开启 WAL。数据库固定放在本地用户目录（WAL 不能放在网络文件系统上） |
| 语法高亮 | **`src/syntax/`：Winc 的 winc-syntax 翻译成的 C**（67 种语言，表驱动的逐行词法，4 字节行首状态）。语言表 `lang_table.c` 由 `tools/winc-syntax-langs.py` 从 Winc 的 Rust 源码生成，不要手改。`tests/unit/test_syntax.c` 是差分测试：`tests/unit/data/syntax/expected.txt` 由 Winc 原版（`tools/winc-syntax-dump`）生成，要求逐 token、逐状态一致；改词法器后必须仍然零差异。UI 线程同步着色（`ui/look/syncolor.c`：token 转成 CUI 的 `.spans`，颜色来自主题），文件预览、diff 和聊天代码块都走它；代码块的结果按语言和代码的 hash 缓存在 read model 里。tree-sitter 已移除（2026-11-24），app 从 22 MB 降到 3.9 MB |
| 终端 VT 解析 | **libghostty-vt `vt-1.0.1`**（MIT，C ABI）。`tools/build-libghostty-vt.sh` 用 `tools/` 下的 Zig 0.17.1 编译，再把头文件和 `.a` 放进 `third_party/libghostty-vt/`；CMake 只链接这个 `.a`。t3code 锁定的 revision `3ff6d08` 需要 Zig 0.15.2，而 Zig 0.15.2 在 macOS 26 上连 hello world 都链接不了，所以不用它。**必须加 `-Dsimd=false`**：开 SIMD 会引入 C++ 的 Highway 和 simdutf；关掉后只依赖 libc。它内置 Wuffs（Apache-2.0，已接受）解码 Kitty 图片的 zlib 数据。静态库 11.6 MB（归档文件，不是链接增量）。由它负责终端状态、回滚区、Kitty 键盘和图形协议；`src/ui/term/term.c` 用 `cui_canvas` 逐格绘制。|
| 终端里的 PNG（Kitty 图片） | **Wuffs**：直接用 `libghostty-vt.a` 里已有的那份实现。`third_party/wuffs/` 只放同一 commit 的头文件，`src/ui/term/png.c` 只包含声明。原计划用系统解码器（ImageIO、WIC），后来放弃：fuzz 发现 ImageIO 解码截断或损坏的 PNG 时会在 CoreGraphics 里泄漏，每张约 4 KB；Wuffs 为不可信输入而写，三个平台用同一套 |
| Git | 以子进程调用 `git` 和 `gh` CLI |
| 界面文字（i18n） | **自己写的 Fluent 子集**（`src/ui/lang/`，照 Winc 的 winc-i18n）：文案在 `locales/<语言>/*.ftl`（en-US 是源语言，zh-CN 缺的条目显示英文），`tools/gen-i18n.py` 生成 `tr_table.c` 和 `tr_ids.h`（不要手改；改了 `.ftl` 就重新生成，`run.sh` 用 `--check` 检查）。代码里 `TR(id)` 取静态文本，`TRF`/`TRS` 代入变量（`TS` 字符串、`TN` 数字，数字参与 `[one]`/`[other]` 复数选择），`$platform` 总是可用。查找是数组下标，每帧不分配。界面上不再写英文字面量 |

- 纯 C 带来的内存安全风险用这几样手段兜住：按生命周期分配的 arena；用“指针 + 长度”的切片表示字符串；开 ASan/UBSan 的调试构建；对所有解析外部输入的代码做 fuzz（`tests/fuzz/`：agent 输出分帧、三个驱动、git `-z` 输出、语法词法（`fuzz_syntax`）、全局搜索的匹配（`fuzz_search`，含正则）、带捕获组的正则引擎（`fuzz_rx`）、大纲的符号提取和代码块划分（`fuzz_symbols`）、转到定义和查找用法（`fuzz_definition`）、文档文本的编辑和撤销（`fuzz_text`）、字体文件的 face 查找、终端字节流、运行配置（`fuzz_runconfig`：`run.json` 和用来识别命令的项目文件）、导入的会话文件（`fuzz_import`：Claude Code 和 Codex 自己存的 jsonl）、图片解码和 Markdown 里的图片路径（`fuzz_image`）、Mermaid 思维导图（`fuzz_mindmap`）、MCP 服务的 HTTP 请求（`fuzz_http`））。

## 目录

`src/` 按层分目录，**每层只能 include 它下面的层**。`tools/check-deps.sh` 会检查这一点，`tests/run.sh` 也会跑它：

| 层 | 目录 | 内容 | 可以依赖 |
|---|---|---|---|
| 基础 | `src/base/` | 字符串、`yc_buf`、路径、数据目录（`util.c`） | 只有 libc |
| 纯库 | `src/text/` | 编辑中文档的文本（piece tree，可挂一个编辑监听）、撤销事务、缩进识别、书签、模糊匹配（`fuzzy.c`）；搜索匹配（`searchmatch.c`：字面量或正则逐行匹配，以及 Include/Exclude 的 glob）；带捕获组、不回溯的正则引擎 `rx.c`（Pike VM，Rust regex 语法的子集：命名组、惰性量词、`{m,n}`、`\b`、`(?i)`、类相减），大纲、转到定义和搜索的命中位置都用它；老的 `regex.c` 只判断是否匹配。不碰线程，不读文件 | base |
| 纯库 | `src/syntax/` | 语法词法（翻译自 Winc，见上表）、符号、作用域、转到定义 | base、text |
| 纯库 | `src/diagram/` | Mermaid 思维导图（`mindmap.c`：按缩进成树、形状、`<br>`，跳过 `::icon`、`:::class`、`%%`；左右两侧的整齐树布局，文字尺寸由调用方量；最多 512 个节点、16 层） | base |
| 纯库 | `src/media/` | 图片解码（`image.c`：PNG、JPEG，用 libghostty-vt.a 里的 Wuffs；按比例缩小）。core 的 `RK_IMAGE`、终端的 Kitty 图片、粘贴图片的缩略图都用它 | base |
| 契约 | `src/proto/` | core 和 UI 之间的全部约定：`msg.h`（EV_*/CMD_* 和它们用到的枚举）、`msg.c`（`yc_msg` 和队列）、`link.h`（UI 连接 core 的唯一入口，现在由 `core/core.c` 在进程内实现，以后由远程传输实现） | base |
| 平台 | `src/os/` | 所有因平台而异的代码，每种能力一个头文件。core 用的：`proc`、`pty`、`env`、`trash`、`win32`；UI 用的：`wake`（跨线程唤醒、Dock 徽标、任务栏闪烁）、`sysfont`（启动时的中文字体、按字符找字体）、`filemap`。实现按后缀分：`_posix`、`_win`、`_mac`、`_x11`、`_fc`、`_other` | base |
| 服务端 | `src/core/` | core 线程（libuv 事件循环）：`core.c`、`state.c`、`store.c`，以及 `agent/`（agent 目录、ACP 传输、三个驱动）、`git/`、`fs/`（文件、备份、搜索、格式化）、`term/`（shell、运行配置）。各文件的分工见 `src/core/core_internal.h` 开头的表 | base、proto、text、syntax、media、os；**不碰 ui，也不碰 CUI** |
| 客户端 | `src/ui/` | UI 线程：read model（`model.c`）、用户操作（`actions.c`，一律变成 CMD）、会话、快捷键、设置（`settings.c`）；`lang/`（界面文字）、`kit/`（视图共用的组件）、`look/`（主题、图标、字体、着色）、`views/`（窗口的各个部分）、`editor/`、`term/`（终端模拟器和面板）、`test/`（自测和基准）。各文件的分工见 `src/ui/ui_internal.h` 开头的表 | base、proto、text、syntax、media、diagram、os、CUI；**不碰 core** |

- 新文件放进它所属的层和子目录，同时更新这一层的文件表（`core_internal.h` 或 `ui_internal.h`）和 `CMakeLists.txt` 里这一层的列表（`YC_*`）。两边都要用的代码往下沉到 base、text 或 proto，不要让 ui 去 include core，反过来也一样。
- 一个子目录只放一个领域的代码（`os/` 例外：文件按“能力_平台”命名，平铺即可）。一个文件超过 2000 行左右时按职责拆开，现有两个超过的：`ui/editor/editor.c`、`ui/test/selftest.c`。
- 生成的文件（`syntax/lang_table.c`、`ui/look/filekinds_table.c`、`ui/lang/tr_table.c`、`ui/lang/tr_ids.h`）不要手改。
- `tests/`：`run.sh`（回归）、`unit/`（不需要 UI 和 agent 的单元测试，`ycode_unit`，目录里的 `*.c` 自动编进去）、`fuzz/`（fuzz target、种子语料、替换 agent 进程的 `fake_rpc.c`）、`mock_acp.py`、`bench.sh`、`pixel/`。
- `third_party/cui`：UI 库（上游 https://github.com/yappologistic/CUI，MIT），vendored 在这里并直接改源码（不用补丁序列）。修改前先读并遵守 `third_party/cui/CLAUDE.md`：组件提纲、截图逐字节一致、soak 指纹、CHANGELOG。上游、基于的版本和 ycode 加的改动记在 `third_party/cui/README.ycode.md`，每加一项改动同步更新它。
- `sources/t3code`：只用来参考设计，不复用代码，也不对接它的私有 RPC 协议。设计编排、provider、checkpoint 之前，先读 `sources/t3code/docs/internals/` 里对应的文档。
- `sources/Winc`：Rust 写的编辑器（Apache-2.0），ycode 的 UI、编辑器和高亮以它为样本，**可以借鉴，也可以翻译成 C**。每处引用都要致谢：翻译的文件开头写 `/* Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/<路径>, Apache-2.0. */`，只借了常量或片段的在旁边注明出处，并更新根目录的 `NOTICE`。界面上不出现 Winc 的名字、图标和主题名。复刻阶段 UI 照 Winc 逐像素对齐过（参考图和标准见 `research/ycode-ade-设计.html` 第 8 节）；那个阶段已结束，之后的界面改动不再要求和 Winc 一致。
- `third_party/`：vendored 依赖（CUI、libuv、yyjson、SQLite、libghostty-vt、wuffs 头文件）。`tools/` 放构建、vendoring、检查脚本（`check-deps.sh`、`check-cross.sh`）、fuzz 脚本和 Zig 工具链。
- `research/`：调研报告（本地 HTML）、`bench/`（测试程序和测量脚本）、`notes/`（报告的 Markdown 原稿和资料）。ADE 的总体设计：`ycode-ade-设计.html`；**界面形态（A、C 两个布局预设，标签、窗格、终端按 root）和落地顺序：`ycode-界面形态.html`**；**接下来的五件事（去掉浏览线程按 root 定位、会话草稿、没有会话时的面板、标题栏和面板按钮、层级缩进）：`ycode-root与会话草稿设计.html`**；**异步资源层、调度、流控和远程就绪的设计：`ycode-异步资源设计.html`**；**对话页优化（agent 能力抽象：思考强度、速度档；工具行、子 agent、后台任务、粘贴图片）：`ycode-对话页优化设计.html`**；**和 t3code、Cindy、Orca 的差距与可借鉴之处、补齐的顺序：`ycode-竞品差距与借鉴.html`**（2026-11-27；agent 通信、多 agent 调度、多供应商的源码级拆解在 `cindy_t3code_agent_and_model_research.md`）；Winc 调研：`ycode-ade-winc调研.html`；Winc 参考截图：`winc-ref/`；主报告：`cui-agent-desktop-research.html`；协议、依赖、平台方面的核实结论：`纯C Agent 桌面应用深度调研.html`。
- 根目录只放构建入口和文档。构建输出都在 `build*/` 里，本地草稿（问题截图等）放在 `tmp/`，两者都不进版本管理。

## 构建与测试

- 开发构建：`cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON && cmake --build build -j8`。
- **测什么、什么时候全量**：小任务只测改到的内容：`ycode_unit`（或其中相关的那几项）加上受影响的那一两个自测场景，单独跑（`env ... YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_<名字>=1 build/ycode`，数据目录照 `tests/run.sh` 的 `fresh` 带 mock agent）。**全量 `tests/run.sh` 只在一批较多的改动做完、或改动较大时跑**（core 的消息处理、协议、会话格式、`model.c` / `chrome.c` / 自测的步骤机制这类共用代码），全量现在要十几二十分钟。汇报时写明跑了哪些、全量留到什么时候。
- **`tests/run.sh`**：先跑单元测试 `ycode_unit`，再用 `tests/mock_acp.py`（脚本化的 ACP agent，不调用模型）把每个自测场景跑一遍。新功能要给 `src/ui/test/selftest.c` 加一个场景，并在 `tests/run.sh` 里登记；不需要 UI 的部分写进 `tests/unit/`。`run.sh` 还会检查视图只用 kit，并跑 `tools/check-deps.sh`（层的依赖方向和 R1）。自测靠 `YCODE_SELFTEST*` 环境变量驱动真实 UI，截图写进 `YCODE_SHOT_DIR`（不设就不截图）；改到界面时要看截图。**自测时窗口是隐藏的**（`cui_app_desc.hidden`：不上屏、不进 Dock、不抢焦点，照常渲染和截图），不打扰用户；要亲眼看时设 `YCODE_SELFTEST_SHOW=1`。自测整体有时限（`YCODE_SELFTEST_TIMEOUT`，默认 600 s，`run.sh` 设 180 s），超时打印 `selftest: timeout at step N`；结束时打印 `selftest: queues ...`（队列峰值、单帧最多应用的事件数），场景可以对它断言。`YCODE_AGENT` 指定的 agent 不在目录里时自测直接失败（否则 core 会换成默认的真实 agent，消耗额度），所以手动跑自测要用 `tests/run.sh` 里 `fresh` 那样带 mock 的数据目录。
- 测试一律用 `YCODE_DATA_DIR` 指向临时目录，不碰用户真实的 `~/Library/Application Support/ycode`；“移到废纸篓”在测试里用 `YCODE_TRASH_DIR` 指向临时目录，不碰用户真实的废纸篓。
- 改到真实 agent 驱动时，用 `YCODE_AGENT=claude-code` / `codex-cli` / `omp` 跑一次自测，每次运行都会消耗用户的额度。
- **改到 core 或解析外部输入的代码后**跑 `tools/fuzz.sh replay`（fuzz_driver 直接调 core，没初始化的新模块会在这里崩）；**改到解析外部输入的代码后跑 `tools/fuzz.sh 60`**：每个 target 跑 60 秒，需要 Homebrew 的 LLVM（`brew install llvm`，Apple clang 没有 libFuzzer）；`tools/fuzz.sh replay` 只回放种子。发现的崩溃输入复制进 `tests/fuzz/corpus/<target>/` 当回归种子。终端 target 用 fork 模式跑：只在 ASan 下，libghostty-vt 的内存会随输入增长（它自己的分配器统计显示没有未释放的内存，普通构建也不增长），会被当成 OOM。
- `tests/pixel/run.sh`（和 Winc 截图逐像素比对，`tools/pixdiff`）只在复刻阶段用过，**之后不再要求跑，L1/L2 不再要求为 0**（2026-11-25 起）。界面改动看自测截图即可。文字纵向位置仍用 `ui_text_top`（Winc 的 optical center 规则），不要用 `cy - height/2`。
- **性能预算**：`tests/bench.sh [start restore memory scroll type chat open size]` 用 Release 构建（`build-bench/`）按设计第 15 节测量，超预算的行写 OVER 并返回 1；驱动在 `src/ui/test/bench.c`（`YCODE_BENCH`）。帧耗时只算 UI 线程的构建（模型、事件、组件），不含 GPU 绘制和上屏；基准模式不截图（读回会占 GPU 内存）。现状（2026-11-25，本机，macOS 默认用 Metal 渲染器，另有一个 ycode 在运行）：冷启动 190–250 ms，略超预算 200，几乎全是 AppKit：`[NSApplication sharedApplication]` 约 60 ms、建 `NSWindow` 约 80 ms，ycode 自己的初始化约 3 ms、第一帧前的事件约 20 ms（`start-*` 各行是分解）；内存约 125 MB（预算 150 MB：驱动约 50 MB、三块整屏缓冲约 55 MB、ycode 自己约 19 MB；压内存不提升性能，不做）、滚动 0.2–0.4 ms、按键 1.3–1.9 ms（`read_line` 先读 512 字节，原来每行复制 40 KB）、对话（`chat`，2026-11-26 起是数据库里一条 1 万条目的线程）滚动 p95 0.7 ms、打开 34 ms（`chat-open`，预算 50）、1 GB 打开：文件在系统缓存里约 240 ms，刚写完 1 GB、缓存被挤掉时 450–1100 ms（预算 300）、app 4.3 MB。`CUI_RENDERER=opengl|software` 可以换渲染器。启动时间和内存随历史条数的增长用 `research/bench/history/run.sh` 测：2026-11-25 基线 137 MB、206 ms，8 万条历史时 708 MB、444 ms（设计第 1 节）；第 2 步（条目按需）之后 8 万条时 139 MB、226 ms，不再随历史增长。重启（`restore`，预算 50 ms）测恢复的窗口要显示的东西（文件树、当前文件、对话、git 状态、agent 目录）在第一帧之后多久到齐，`research/bench/restore/run.sh` 是单独的脚本（五次重启，`TAB=thread` 恢复到线程标签）：2026-11-26 原来要到第 10–14 帧（第一帧之后 100–130 ms）才一起到，原因是 agent 目录在 core 的 loop 上沿 PATH 逐个 stat（约 100 ms，期间别的资源算好了也发不出去），改到线程池后是第 2 帧；再让 `main.c` 在建窗口之前先应用 core 的第一批消息和会话、订阅恢复的窗口一开始就要的键（`ui_session_prefetch`，最多等 core 30 ms），答复在建窗口的两百多毫秒里就到了，现在全部在第 1 帧，3000 条的线程正文在第 2 帧（第一帧之后 4 ms）。单个长线程用 `research/bench/thread/run.sh` 测：第 5 步之前 1 万条打开 338 ms（最慢一帧 47.8 ms）、292 MB，之后 34 ms（最慢一帧 0.3 ms）、148 MB。
- 改到 Windows 或 Linux 代码后跑 `tools/check-cross.sh`：用 Zig 交叉做语法检查，因为这里没有 Windows 和 Linux 机器，那两个平台尚未实际运行过。
- 改 CUI 后，在独立构建目录里跑它的 `ctest`。`cui_test_window_state` 在这台机器上本来就失败（窗口管理器的位置问题），与改动无关。`cui_tests` 另有 6 条已知失败（`tests/test_main.c` 637、1494、1497、1508：下拉选择用指针打开后再用 ↓ ↵ 选，选不中），2026-11-26 核实过不是那天的改动带来的，待排查，怀疑是“用指针打开的菜单一开始没有高亮项”那项改动。
- 打包：`tools/package-macos.sh` 生成 `build-release/ycode.app`（约 3.9 MB），默认 ad hoc 签名；设置 `YCODE_SIGN_ID` / `YCODE_NOTARY_PROFILE` 时做 Developer ID 签名和公证。
- 更新依赖：`tools/build-libghostty-vt.sh`（换 libghostty-vt 时，把它 `pkg/wuffs` 锁定的 `wuffs-v0.4.c` 也复制到 `third_party/wuffs/`）；Winc 的文件类型表（`theme/kinds.rs`）更新后跑 `tools/winc-file-kinds.py` 重新生成 `src/ui/look/filekinds_table.c`（不要手改）；Winc 的语言表更新后跑 `tools/winc-syntax-langs.py` 重新生成 `src/syntax/lang_table.c`，并按 `tests/unit/data/syntax/README.md` 重新生成差分测试的期望结果。

## 架构约定

- **术语沿用 t3code 的 glossary**：Environment / Project / Thread / Turn / Session / Checkpoint / Runtime mode / Interaction mode。界面中文里 Thread 叫“会话”（agent 产品的通行叫法），英文仍是 Thread；代码里照旧叫 thread。
- **core 拥有状态，UI 只有副本。** core 维护线程和 item，item 以 upsert 方式写入 SQLite（每秒刷新一次脏 item，turn 结束时立即写）。**条目按需在内存里**：启动只读 projects 和 threads（threads 行里存 turns、items、last_seq，schema 1；items 行里存 text_len、lines、out_len，并有覆盖它们的索引 `items_index`，schema 2；待验收的一轮在 `review` 列，schema 3；上下文用量在 `usage` 列，schema 4；子 agent 的对话是带 `parent`、`parent_seq` 的线程，schema 5；排队的消息在 `queue` 列，schema 6；列表的置顶、归档、稍后到期时间在 `pinned`、`archived`、`snooze_until` 列，schema 7；换 agent 时的轮数在 `handoff` 列，schema 8；`PRAGMA user_version`，迁移按版本逐步、每步全部或全不）。只是看一个线程时不把它读进内存：它的索引（`RK_ITEMS`）只读 `items_index`，每一页（`RK_PAGE`）读 64 行，都在 IO 车道用只读连接；条目在命令需要时（prompt、revert 先排队，`yc_thread_defer`）才在 IO 车道读入，读入后索引和页改由内存提供（上次异常退出留下的未答复审批、没结束的工具调用，两条路都用 `stale_fix` 处理成一样）；工具输出超过 5 KB 时内存里只留头尾各 2 KB（`proto/items.h` 的 `yc_out_cut`，数据库里是全文，写回时不覆盖它），没人订阅、没有会话、空闲 `YC_UNLOAD_SECONDS`（30 s）后从内存释放；读入后以条目为准纠正行里的计数。`EV_ITEM`/`EV_APPEND`/`EV_TRUNCATE` 只发给订阅了该线程条目的 UI；侧栏、标题栏要的“等你”、条目数、turn 数、turn 开始时间来自 `EV_SUMMARY`，UI 不扫描条目推导。现在还没有 t3code 那种事件日志、projection 和 outbox，那是远程和多客户端时的目标；不要在 UI 里推导或修改核心状态。
- **唯一例外：编辑中的文档文本归 UI 线程**（按键到出帧要在 4 ms 内，不能来回走消息）。core 仍然负责读写盘、监视文件、格式化和外部改动检测；UI 只拥有内存里正在编辑的版本。
- **core 不发英文**：要给人看的文字（toast、错误、对话里的提示、权限卡片的标题和选项、驱动给的模式名）用 `YC_T("core-…")` 或 `yc_t(id, a, b)`（`proto/msg.h`：开头一个 `\x01`，变量用 `\x1f` 隔开），UI 显示时用 `yc_tr_core` 换成当前语言（R5：语言归客户端）；外部程序的原话（git 的 stderr、agent 的错误）照原样传。新加这类文字时在 `locales/*/core.ftl` 里加条目。
- **设置**：`ui/settings.c` 是设置表（键、种类、默认值、范围，键名照 Winc 的 `editor.stickyScroll` 式样），值都是 int；core 的 `core/settings.c` 保存改过默认值的键（数据库 `ui_state` 的 `settings` 一项），启动时在 `EV_HELLO` 之前发 `EV_SETTINGS`（第一帧就有语言和主题），改动走 `CMD_SETTINGS_SET`（带 seq，后发先到的旧答复不覆盖）。设置窗口（`views/settingsview.c`，⌘,，1040×720，比 Winc 的 800×560 大，给以后的复杂页面留地方）：左边页列表和搜索，右边按 `ROWS` 表分组列出；表外的页（Agent、快捷键、关于）自己构建。新设置：在 `settings.h` 加 `PREF_*`、在 `settings.c` 的表里加一行、在 `ROWS` 里加一行、在 `.ftl` 里加名字和说明，读值的地方用 `ui_pref`。
- **core 与 UI 之间只传 `yc_msg`（`src/proto/msg.h` 里的 EV_*/CMD_*）**，即使现在跑在同一进程里，这样以后能把 core 拆成 daemon 支持远程。远程模式（包括 TLS 选型）推迟，届时再定。消息必须能经 `proto/wire.c` 编码再解码（二进制带长度，不放指针）；`YCODE_WIRE=1` 让进程内的每条消息都走一遍，`run.sh` 有这个场景，解码器有 `fuzz_wire`。UI 启动时先发 `CMD_HELLO`（协议版本），core 回 `EV_HELLO`（epoch、client id）。
- **UI 要显示的数据是资源**（设计第 4–7 节）：视图每帧 `ui_res_use(键, 优先级)`（`ui/res.c`），帧末注册表订阅新键、改优先级、不用 2 s 后退订（只算构建过的帧），退订后的副本按字节预算缓存，再订阅时带上版本，没变就回 `RES_SAME`。core 的 `core/res.c` 按键计算（经调度器的车道）、比 hash、发 `EV_RES`；被修改类命令影响的键用 `yc_res_invalidate*` 让它重算。键里文件类资源的 id 是 root（同一文件夹的线程共用，`EV_PROJECT` i1、`EV_THREAD` i3）。现有资源：`RK_AGENTS`、`RK_BRANCHES`、`RK_REPOS`、`RK_RUNCONFIGS`、`RK_ITEMS`（线程的索引：每条 32 字节，seq、类型、状态、版本、文字的字节数和行数、工具输出被截时的全长，没有正文；之后推增量 `EV_ITEM`/`EV_APPEND`/`EV_TRUNCATE`）、`RK_PAGE`（线程第 n 页 64 条的正文，长输出截过）、`RK_TOOLOUT`（一个工具的完整输出，工具卡片展开时才取）、`RK_DIR`（文件树展开的目录）、`RK_FILE`（一个文件的磁盘快照：类型、大小、mtime、inode，不超过 1 MB 的文本带内容；每个窗格的编辑器各自订阅自己的文件，版本变了就是磁盘上改了，新内容随版本一起来，直接合并；编辑器打开时用 `ui_res_take` 把文本接走，注册表的副本只留版本和元数据，别的窗格或预览要用时 `ui_res_refetch` 再要一次同一版本；超过 1 MB 的只有元数据，编辑器自己读或映射，是 R1 的例外）、`RK_BACKUP`（某个文件夹里一个文件的未保存备份，按 root；备份文件名按文件夹路径，2026-11-26 之前按线程起名的旧备份照样能找回，下一次备份或保存时删掉；编辑器从磁盘打开文档时取一次，用完 `ui_res_forget`）、`RK_MARKS`（改动行标记，core 用 `text/linediff.c` 算，和 CUI 的 diff 视图同一算法，`test_linediff` 逐块对比）、`RK_GITSTATUS`（文件树的 git 字母，按 root）、`RK_AGENTCHG`（turn 进行中 agent 改过的文件，按线程，和本 turn 的第一个 checkpoint 比）、`RK_CHANGES`（Git 视图的改动列表：某一轮的按线程，工作区（第 0 轮）的按 root，带 linediff 算的准确 +/-，不带文本）、`RK_DIFFFILE`（一个文件的旧、新、暂存区文本，只取正在显示的那个文件）；`RK_FILEINDEX`（文件夹里 git 列出的全部文件路径，只在快速打开或输入 @ 时订阅，关掉后照常退订，走 GIT 车道，root 里有变化时重算、至少隔 2 s）、`RK_SEARCH`（一次搜索：键是 root、`YC_SEARCH_*` 和 `yc_search_spec` 拼成的路径，命中分批推送：先 `RES_SNAP`，之后每批一个 `RES_DELTA`，从线程池直接发出（`yc_res_stream_put`，任务被取消后丢弃），最后一行 `\tdone`；换查询就用 `ui_res_let_go` 立即退订旧键，旧搜索在下一个文件处停下；搜完的键再订阅时版本没变就回 `RES_SAME`，不重搜，要重搜用 `ui_res_refresh`，没订阅时它让下一次订阅带上 `RES_FRESH`）；按线程的 git 资源（`thread_key`）的文件夹和 checkpoint ref 由 core 从线程推出；git 状态类资源（`WATCH_ROOT`）对 root 里的任何变化都重算，但两次之间至少隔 1 s（`min_ms`），Linux 上另外每 10 s 看一次（非递归监视看不到深层的改动）；提交、暂存、放弃、恢复等 git 修改结束后 `git_changed` 让这一 root 的 git 资源重算，checkpoint 拍完让对应 turn 的 `RK_CHANGES` 重算；文件和目录类资源由 `core/fs/watch.c` 的目录监视触发重算（macOS/Windows 每个 root 一个递归监视，Linux 每个目录一个；75 ms 去抖，一次超过 256 个路径按“整个 root”处理；`.git` 里只认 HEAD、index、refs），监视触发的重算没变化就不发消息；新的显示数据都做成资源，不再加“请求 + 回复事件 + loading 标志”。一直显示的指示（视图切换条上 Git 图标的点、侧栏的“等你”）不能依赖某个视图打开时才订阅的资源：在一直构建的地方用 `YC_PRIO_BACKGROUND` 订阅一个便宜的资源（Git 的点用文件树的 `RK_GITSTATUS`，不用 Git 视图的 `RK_CHANGES`），或者由 core 放进摘要。修改类命令（保存、提交、切分支……）仍是 CMD。
- **线程规则**：`cui_ctx` 只在 UI 线程使用，worker 线程从不调用 CUI。UI 线程每帧开头 drain 一次事件队列，应用到 read model 上。core 推完事件后调用 `yc_wake_ui`：Win32 用 `PostMessageW(hwnd, WM_NULL)`，macOS 用 `[NSApp postEvent:]`，X11 用另一个 Display 连接 `XSendEvent`。git、文件读写、搜索、格式化、备份都经 `core/sched.c` 的车道进线程池（IO 2、GIT 2、BULK 1、NET 1，池 8 个线程；不要直接调 `uv_queue_work`）：读取类任务带键（新请求替换排队中的旧请求），修改类任务 `YC_TASK_KEEP` 并按仓库或文件串行，任务的截止时间和取消由调度器设到 `yc_run` 上。工作函数只能调用 `yc_emit` 和 gitops，改核心状态放在 after 回调里（`ran` 为 false 表示被替换、没有运行）。core 到 UI 的队列只在由空变非空时唤醒 UI，UI 每帧最多 drain 4 ms / 8 MB（`ui/main.c`）；终端按信用读（`CMD_TERM_ACK`，`YC_TERM_CREDIT`）。
- **agent 接入通过驱动接口**（`core_internal.h` 里的 `yc_driver`）。驱动只通过 `yc_ev_*` 报告事件，不直接操作 item；配置项统一用 ACP 的 `configOptions` 形状，按 `category` 分：`mode`、`model`、`thought_level`（思考强度）是 ACP 的，`_speed`（速度档）是 ycode 自己的；只报告这次会话真的有的（按当前模型：Claude 取 `initialize` 的 `models[].supportedEffortLevels`，当前值用 `get_settings` 的 `applied.effort`，改用 `apply_flag_settings {effortLevel}`，立即生效；Codex 取 `model/list` 的 `supportedReasoningEfforts` 和 `serviceTiers`，当前值先用 `thread/start` 回复里的 `reasoningEffort` / `serviceTier`，选了就在每次 `turn/start` 带上 `effort` / `serviceTier`，`"default"` 是标准速度）；强度的名字用 `yc_effort_name`。输入框底部一行是紧凑的选择块（kit 的 `kit_chip`：标志、文字、小箭头，左右各 6）：agent 是“标志 + 名字”一块（会话开始后只显示），模式等各一块，模型和思考强度是连成一体的两块（`KIT_CHIP_LEFT` / `_RIGHT`，平时和别的块一样没有外框，中间一道细线，各自悬停、各开各的菜单：“GPT-6-Sol | 中”），速度是一个闪电开关，提示里是 agent 自己对它的说明（“2x speed, increased usage”）；这些菜单带动画（`kit_menu_opts.motion`，CUI 的 `cui_popover_opts.motion`，其余菜单仍是 Winc 的无动画）。模型有 `MODEL_SEARCH_AT`（7）个以上时菜单顶部有搜索框（名字或值，不分大小写），列表最多 `MODEL_ROWS`（10）行高、超出滚动，打开时滚到当前那个。还没有会话的线程（重启后的老会话）和草稿一样显示这个 agent 上次报告的选项（`cached_options`，`ui_thread.configs_live` 区分）；在上面选了，core 记进 `want_config`（`yc_want_put`；ACP 驱动在会话就绪前收到的也这样），会话启动时生效。选择不随会话保存到下次运行（模式、模型也一样），见 `research/ycode-对话页优化设计.html` 第 2 节。输入框的附件和发送按钮是 26 的圆形（CUI 的 `cui_composer_opts.button_size` / `.round_buttons`）。**运行中的会话**（`research/ycode-竞品差距与借鉴.html` 第 4 节，2026-11-27）：agent 运行时发的消息默认排到这一轮之后（`PREF_FOLLOWUP`，⌘↵ 用另一种；CUI 的 `cui_composer_opts.send_while_busy` 和 `CUI_COMPOSER_ALT`），也可以插进正在进行的这一轮（`CMD_PROMPT` 的 i1 为 1；驱动的 `steer`：Claude 在这一轮进行中再写一条 user 消息，实测会被这一轮读到；Codex 用 `turn/steer`，带 `expectedTurnId`，这一轮已结束时返回错误，`yc_ev_steer_failed` 改为排到队首；ACP 不能，照样排队；“/”命令不插话）。插进去的是条目种类 `IT_STEER`（不算新的一轮）。队列在 core（每线程最多 `YC_QUEUE` 条，存在 threads 行的 `queue` 列），`EV_QUEUE` 发给 UI，对话末尾画成带编辑 / 删除 / 立即发送的气泡；一轮正常结束自动发下一条，停止或出错后暂停（重启后也暂停），按“继续”（`CMD_QUEUE` 的 `YC_QUEUE_RESUME`）。停止请求 `YC_STOP_GRACE`（15 s，测试用 `YCODE_STOP_GRACE`）后线程还在跑就标“无响应”（`EV_STATUS` 的 i2），输入框上方出现“强制停止”（`CMD_FORCE_STOP`：驱动 `shutdown`，杀进程组）；Codex 在这一轮还没有 id 时收到的停止先记下，拿到 id 再发。额度：Claude 的 `rate_limit_event`、Codex 的 `account/rateLimits/updated` 统一成窗口列表（`yc_ev_limits`，按 agent 缓存在 `RK_AGENTOPTS` 的 `limits:<agent>`），状态栏显示“5h 34% · week 77%”；撞限额（Claude：`rate_limit_event` 为 rejected 且这一轮出错；Codex：`usageLimitExceeded`）时错误条目的 input 带 `continue_at`，到重置时刻加 `YC_LIMIT_MARGIN`（60 s，测试用 `YCODE_LIMIT_MARGIN`）后，如果期间没发过消息就自动继续（这一轮有产出发“Continue where you left off.”，没有就重发原消息），错误下面可以“不用了”（`CMD_NO_AUTO_CONTINUE`）。系统通知（`os/notify.h`，`PREF_NOTIFY`）：一轮完成、出错、等你批准，只在你没看着这个会话时发；只有一条请求在等时通知上有“允许一次 / 拒绝”，在通知上答复和点卡片一样（`view.c` 的 `notifications`）。macOS 用 UNUserNotificationCenter，**只在 app 包里有**（直接跑 `build/ycode` 没有 bundle id，不发），Windows、Linux 还是空实现（`notify_other.c`）。**审阅和会话管理**（`research/ycode-竞品差距与借鉴.html` 第 5、6 节，2026-11-27）：diff 标签里选中一处改动，工具栏“批注”写下意见（`views/annotate.c`，按线程或按文件夹的工作区存在 UI，最多 `UI_NOTES`），diff 上方列出批注（点一条回到那一处），“发送给 agent”把它们拼成一条消息（文件:行号、代码、批注）发给 diff 所属的会话（工作区的发给 `ui_thread_on_root`），运行中就排队。提交卡片“用 AI 写”（`CMD_GIT_MESSAGE`：core 在 NET 车道取要提交的 diff（暂存区的，否则工作区的，加上未跟踪的新文件开头），截到 24 KB，交给 Claude Code 的 `-p --model haiku --effort low`，没有 Claude 就用 `codex exec -`；测试用 `YCODE_TEXT_CMD`；命令行在 core 的 loop 上算好再交给线程池），结果填进提交框，不自动提交；更多菜单“创建 PR…”（`CMD_GIT_PR`：`gh pr create --fill --web`，在浏览器里确认）；提交失败（钩子、冲突）时卡片下方显示 git 的话和“交给 agent 修”（发给这个文件夹的会话：修好但不提交、不绕过钩子）。会话列表顶部有搜索（标题、项目名，归档的也算），“等你”之后是“置顶”，项目组里不放置顶、归档、稍后处理的，后两者在底部各一组；右键和 ⋯ 菜单：置顶、1 小时后 / 明天上午再提醒、归档（`CMD_THREAD_MARK`、`EV_MARKS`，core 在稍后的时间到了时清掉），做完 5 秒内列表顶部可以“撤销”。“回到这里”的确认框多了“保留文件”（`CMD_REVERT` 的 seq 为 1：只回退对话），回退后那条消息（连附件）回到输入框（`ui_revert`）。**输入框和历史**（第三批，2026-11-27）：输入框为空（或正是调出的那条）时 ↑ / ↓ 在这个会话的消息里前后翻（CUI 的 `CUI_COMPOSER_PREV` / `_NEXT`、`.caret_end`；只翻正文在内存里的，即视图附近的页）；对话里选中文字时输入框上方出现“引用到输入框”（`chat.c` 的 `quote_bar`，按下按钮会清掉选区，所以先把文字存下来）；⌘S 把草稿暂存（`composer.c` 的 `stash`，按线程或草稿的项目，本次运行内，最多 16 条），底部一行的“暂存 N ▾”拿回来；粘贴 `YC_PASTE_ATTACH`（8 KiB，草稿只有 16 KB）以上的文字不进消息，交给 core 存成数据目录 `attachments/pasted-*.txt` 作为附件（`CMD_ATTACH_IMAGE` 的 i1 为 1）；粘贴的图片在附件块上有缩略图（`look/thumbs.c`：粘贴时用 Wuffs 解码，从中间裁成方形、缩到 64 像素，按路径缓存 32 张，CUI 的 `cui_composer_opts.attachment_images`；拖进来的文件不读，仍是文件图标）；设置“对话里的工具调用”（`PREF_TOOL_DENSITY`：全部 / 失败的 / 不显示，后者连思考也不显示，正在运行的和子 agent 总显示；`chat.c` 的 `gone_by_density`，按索引判断，不用取正文）。空闲 agent 休眠：能续会话的（Claude、Codex）空闲 `YC_HIBERNATE_SECONDS`（30 分钟，测试用 `YCODE_HIBERNATE_SECONDS`）且没有待答请求、后台任务、子 agent、排队、限额等待时结束进程（`core.c` 的 `check_hibernation`），下一条消息用原来的会话 id 重新启动。导入已有会话（`core/agent/import.c`、`import_scan.c`、`views/importview.c`）：资源 `RK_IMPORTS` 在 BULK 车道扫 `~/.claude/projects/*/*.jsonl` 和 `~/.codex/sessions/**/rollout-*.jsonl`（最多看 5000 个文件，列最新 200 个，每个读开头 256 KB 取会话 id、文件夹、标题；测试用 `YCODE_IMPORT_HOME`），对话框里点“导入”（`CMD_IMPORT_THREAD`）：IO 车道读文件末尾最多 64 MB，解析成条目（人的话去掉 CLI 包的上下文和命令输出，工具调用带结果，子 agent 的对话不要；最多 `YC_IMPORT_ITEMS` 条，太长的丢掉开头并留一条说明），建成线程并记下会话 id，下一条消息就接着那个会话；文件夹还不是项目时先走信任对话框。导入的会话没有 checkpoint，不能回退到导入前的轮次。入口：命令面板、还没有任何会话时的空白页。**同会话换 agent 和 MCP 服务**（`research/ycode-竞品差距与借鉴.html` 8、11 节，2026-11-27）：会话开始后输入框的 agent 块是“把这个会话换给”菜单（`CMD_SET_AGENT`：没说过话的照旧直接换；说过话的由 `core.c` 的 `switch_agent` 结束旧 agent、丢掉它的会话 id，记下当时的轮数 `handoff_turn`，对话里加一条说明）；换过之后的第一条消息由 `core/agent/handoff.c` 把之前的对话（人的话、回复各截到 4 KB，工具调用一行加输出的第一行，超过 48 KB 丢掉最早的）写在前面交给新 agent，条目里只显示这条消息本身；换过 agent 的会话不能回退（两个 agent 都没有那些轮次的会话）。MCP 服务（`core/mcp/`）：core 在 127.0.0.1 的随机端口上开一个 Streamable HTTP 的 MCP 服务（只回 JSON，GET 回 405），每个 agent 启动时拿到自己线程的随机令牌（`uv_random`，令牌就是身份：只能看、只能开同一个项目的会话）：Claude 用 `--mcp-config` 指向数据目录 `mcp/` 下 0600 的文件（令牌不出现在进程列表里），另设 `MCP_TOOL_TIMEOUT`；Codex 用 `-c mcp_servers.ycode.url=…`、`bearer_token_env_var`（令牌在环境变量里）、`tool_timeout_sec`。四个工具：`list_threads`、`read_thread`（`handoff.c` 的文字）、`start_thread`（默认新工作树；这样开出来的会话不能再开，每个会话最多开 `MCP_STARTS` 个）、`wait_thread`（答复挂起到那个会话这一轮结束，`yc_mcp_turn_ended`，不让 agent 轮询；最长 1 小时）。agent 调用这些工具和别的工具一样要你批准：Claude 走 `can_use_tool`，Codex 走 `mcpServer/elicitation/request`（`drv_codex.c` 的 `on_elicitation`，答复是 `{action, content}`，表单按默认值填）。设置“允许 agent 使用其他会话”（`PREF_AGENT_TOOLS`，`agents.ycodeTools`，agent 下次启动时生效）。ACP agent 还没有接（`session/new` 的 `mcpServers`）。自测 `YCODE_SELFTEST_MCP`（mock_claude 真的发 HTTP 请求），真实 agent 用 `YCODE_SELFTEST_MCP_REAL=claude-code` / `codex-cli`（各花一轮，2026-11-27 两个都实测通过）。“/”命令和压缩（设计文档第 12 节）：驱动把命令列表统一成 `[{name, description, hint, group}]`（`yc_cmd_add`；Claude 取 `initialize` 的 `commands` 和 `commands_changed`，Codex 是内置的 compact 加 `skills/list` 的技能，ACP 是 `available_commands_update`），按 agent 缓存（`RK_AGENTOPTS` 的 `cmds:<agent>`）；输入框开头打 `/` 出列表（`composer.c` 的 `slash_menu`），ycode 自己处理 model / effort / fast / rename / clear（`own_command`），其余照文字发给 agent（Claude 的本地命令答复没有流式片段，驱动在一条 assistant 消息之前没有片段时取它的全文）。Codex 驱动把 `/compact` 换成 `thread/compact/start`、`/技能名` 换成技能输入。压缩是条目种类 `IT_COMPACT`（`yc_ev_compact`），画成一条线（`chat.c` 的 `compact_item`）；手动压缩：上下文条的菜单、命令面板（`ui_compact`，agent 有 `compact` 命令时）。对话页的标题栏（A、C 都有）在标题后面显示运行状态（`header_status`：运行中带计时、启动中、等你答复、出错、后台任务、空闲）和上下文条（`header_context`：占用比例，悬停显示 token 数和费用）；上下文用量由 core 存在 threads 行的 `usage` 列（schema 4，`yc_ev_usage` 改了才写），启动时随线程发出，老会话也有。A 的标题栏不再有终端 / 文件 / 变更按钮（侧栏和底部终端已有）。Codex 的上下文用量取 `last.totalTokens`（缓存的输入本来就算在输入里，2026-11-27 之前多加了一遍）。
  - `drv_claude.c`：Claude Code 的 stream-json 控制协议。启动参数照抄官方 SDK；这个协议没有公开规范，所以解析要宽松，未知类型直接忽略。
  - `drv_codex.c`：`codex app-server`，换行分隔的 JSON-RPC，不带 `jsonrpc` 字段。字段名以已安装 codex 的 `codex app-server generate-json-schema` 为准。请求必须带 `params`（没有参数也要 `{}`，否则回 “missing field `params`”：2026-11-27 之前 `model/list` 因此一直失败，模型选择从没出现过）。
  - `drv_acp.c`：通用 ACP v1 客户端，不声明 `fs`、`terminal` 两项客户端能力。
  - agent 目录在 `agents.c`：内置条目加上数据目录里的 `agents.json`，可指定 `driver`。
- **只驱动用户本机已安装的 agent。** 依赖 Node 的 agent（Gemini、Copilot、Qwen、Grok 等）只有在检测到本机有 Node 和对应 CLI 时才启用，应用不安装也不捆绑 Node。只启动用户自己登录过、未经修改的 CLI；应用不接触、不保存凭据；界面上不使用 “Claude Code” 作为本产品的名字。
- **添加项目时确认工作区信任**（`actions.c` 的信任对话框）：agent 会不经确认执行项目里的 hook 和 MCP 服务器。
- **能力如实声明**：权限模式只暴露 agent 原生支持的；按用户设置自动应答审批是允许的，但不能把它当成一种“原生模式”展示。
- **Checkpoint**：每个 turn 开始前在线程池里拍一次快照，快照完成后才把 prompt 交给 agent；turn 结束后再拍一次。快照放在隐藏 ref `refs/ycode/checkpoints/<thread>/<turn>`，用临时 index 构建，不动用户的分支和暂存区。revert 要求驱动能回退对话（`can_rollback`）：Claude 用 `--resume-session-at` 加 `--fork-session`，Codex 用 `thread/revert`；ACP v1 不支持，就不提供 revert。

## 性能、资源与健壮性约束

所有改动都要满足下面这些约束，评审时逐条对照。依据和实测数字见 `research/ycode-异步资源设计.html`（第 1 节是实测，第 18 节讲远程）。现有代码里还有不满足的地方，按那份设计的第 15 节逐步改掉；新写的代码必须满足。

**规模：随视图增长，不随数据增长**
- 内存、启动时间、每帧耗时只能和屏幕上看得见的东西成正比，不能和历史条数、仓库里的文件数、文件大小成正比。启动时不加载、也不推送全部数据；历史、目录、diff、搜索结果一律按需取、分页或分批。
- 每帧不做和总量成正比的重活：分配、解析、测量、着色、diff 只对可见部分做，结果按（键，版本）缓存。滚动区一律虚拟化。列表要显示的汇总（计数、“等你”）由 core 预先算好放进摘要，不在构建时扫描。
- UI 线程上处理一个事件或一次按键，计算不超过 1 ms；更重的放到线程池或 UI 自己的工作线程，结果带上版本再回来。预算：按键到出帧 4 ms，滚动 2 ms，每帧 drain 4 ms。
- 热路径（每帧、每个 token、每一行）不 malloc：用栈缓冲、复用的缓冲，或按生命周期分配的 arena。

**一切都有上限**
- 每个队列、缓存、缓冲、列表都有条数或字节上限，定义成常量，旁边写明到上限时怎么办：丢掉最旧的、截断并标明、背压，还是报错。没有上限的增长按 bug 处理。
- 读外部输入（子进程输出、文件、agent 消息、终端字节）一律带长度上限，超出时有明确的行为，不能 OOM。
- 生产者比消费者快时用背压，不用无界缓冲：终端按信用读 PTY；流式文本每轮 loop 合并成一条消息；只在队列从空变为非空时唤醒 UI。
- 缓存有字节预算和淘汰策略（LRU），大小在指标里看得到。

**不阻塞、能取消、有截止时间**
- core 的 loop 上不读写文件、不等子进程、不跑耗时的 SQL（小的 SQLite 写入除外）；UI 线程不做磁盘 I/O（映射字体文件除外：启动时一次，之后遇到新文字时按需映射；图片预览现在还在 UI 线程上解码，属于待改的例外）。
- 每个子进程和线程池任务都有截止时间和取消路径：git 读操作 30 s，网络操作 120 s 且可以手动取消。取消或超时时杀掉整个进程组，卡住的任务不能永久占住线程。
- 线程池按车道限制并发（IO、GIT、BULK、NET），一条车道卡住不能挡住其他车道。同一个键同时最多一个任务在跑，期间又有变化就在结束后补跑一次。修改类任务不能丢，同一仓库的按提交顺序执行。
- 后台只读的 git 命令加 `GIT_OPTIONAL_LOCKS=0`（不和 agent 抢 `index.lock`），所有 git 命令加 `GIT_TERMINAL_PROMPT=0`。
- 关闭有截止时间：先取消任务，再等修改类任务最多 2 s，然后杀掉子进程。不能因为子进程或网络卡住而退不出去。

**并发与所有权**
- 每份状态只有一个拥有它的线程。跨线程只传消息，或者转交所有权的数据块（一块 blob，交出去以后发送方不再碰）。共享的可变状态只允许少数几处（队列、取消标志），用互斥锁保护，并在旁边注明。C99 没有 stdatomic，不要自己写无锁结构。
- 持锁期间不调用回调、不做 I/O、不做大块分配。
- 异步结果一律带版本，过期的丢弃；增量带 base，对不上就重新同步。新代码统一用资源层的版本（设计第 6 节），不要再各自发明 seq。
- 线程池的工作函数只产出数据；发布结果、修改核心状态都在 loop 上做。

**内存**
- 一份数据只存一份：跨线程时交出所有权，不复制；UI 不把 core 发来的数据在 read model 里再复制一份；文件内容交给编辑器后，缓存里只留元数据。
- 按生命周期分配：一个资源版本一块 blob，一次释放；帧内的临时数据用帧 arena。
- 字符串用“指针 + 长度”的切片，热路径里不 strlen、不 strdup。
- 大文件 mmap 或分块读，不整个读进内存。
- 小分配失败视为致命错误，统一检查后 abort；大分配（文件、图片、diff）失败时要降级并给出提示。
- 固定开销（GPU 驱动、整屏缓冲）不压；随数据增长的部分必须压。

**健壮性**
- 解析外部输入的代码要扛得住截断、超长、非 UTF-8、内嵌 NUL 和恶意内容，而且必须有 fuzz target。二进制数据带长度传递，不当 C 字符串处理。
- 错误分两类。暂时性的（锁被占用、EAGAIN、超时）在订阅期间退避重试，同时显示旧数据并标为过期；永久性的直接显示原因。任何错误都不能让界面一直停在“加载中”。
- 写文件一律先写临时文件再改名，不先截断原文件。
- 不变量在调试构建里 assert；发布构建里不 abort，而是降级并记日志。
- 删除线程、项目或工作树时，属于它的任务、监视、订阅、缓存一并回收。
- 启动时收拾上次异常退出留下的东西：过期的审批、没结束的工具调用、备份、临时文件。

**远程就绪**（设计第 18 节）
- R1：UI 不直接打开项目里的文件，一律向 core 要。`tools/check-deps.sh` 会检查，现有的例外（大文件、图片预览、系统字体、测试）登记在脚本里，并写明原因。
- R2：`yc_msg` 必须能序列化：不放指针，二进制数据放 blob 并带长度。
- R5：状态放对边。窗口布局、标签、未保存的备份、终端模拟器归客户端；项目、线程、条目、checkpoint、信任、agent 目录、环境归 core。
- R6：流带偏移。终端数据按字节偏移计数，以后断线续传时用。
- R7：时间由 core 给。turn 的开始时间、线程的更新时间都来自 core，UI 不用本地时钟推导核心状态。
- 编码层、握手、client id 和请求号（R3、R4、R8）在资源层第 1 步加上；之后的修改类命令都要带请求号，结果按请求号回给发起方。

**度量**
- 性能结论要有测量数字，不凭感觉。改到热路径或数据通路后，跑 `tests/bench.sh` 的相关项和 `research/bench/history/run.sh`，超出预算就是回归。
- 新加的上限、缓存、队列要带计数，能在自测里断言。

## 平台陷阱（实现子进程、PTY 和打包时必读）

实现文件（都在 `src/os/`）：`proc_posix.c` / `proc_win.c`、`pty_posix.c` / `pty_win.c`、`win32.c`、`env.c`。

- **GUI 启动拿不到 shell 的 PATH。** 从 Dock 或开始菜单启动时，应用没有用户 shell 里的 PATH，启动时要用 `$SHELL -i -l -c` 捕获一次环境并缓存，做法参考 VS Code 和 Zed。捕获在 core 的单独线程里做（`core.c` 的 `env_thread`）。读数据库、列目录、读写文件这些用不到它的照常立即处理；要启动程序的命令（agent、终端、git、格式化、搜索、废纸篓，见 `needs_env`）在它就绪前按顺序排队，就绪后再执行；需要 git 的资源（改动行标记、分支……）先记下，就绪后再算。环境只能在 `yc_env_ready()` 之后读（它在另一个线程里写入）。shell 配置慢时（1 秒以上），会话、文件树和文件也是秒出。
- **Windows 子进程**：
  - 用 `STARTUPINFOEXW` 加 `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` 控制句柄继承。
  - 每个 agent 一个不允许 breakaway 的 Job Object，才能杀掉整棵进程树（libuv 的全局 job 允许 breakaway）。
  - 自己按 PATHEXT 解析可执行文件路径（libuv 不处理 PATHEXT）。
- **`.cmd` 脚本与 BatBadBut**：npm 安装的 CLI 在 Windows 上多是 `.cmd` 脚本，经 `cmd.exe` 传参有注入风险。尽量解析成 `node.exe` 加脚本路径直接启动；用户输入一律走 stdin，不拼进命令行参数。
- **ConPTY**：管道必须同步读写，每个会话的输入和输出各占一个线程；`ClosePseudoConsole` 可能阻塞，要在 UI 线程之外调用，并持续读输出直到管道断开。需要较新行为时，随应用附带 NuGet 包里的 `conpty.dll` 和 `OpenConsole.exe`。
- **macOS 分发**：Developer ID 签名 + hardened runtime + notarytool 公证 + staple。不能开 App Sandbox（要启动用户安装的 CLI），所以不上 Mac App Store。

## CUI 补丁与剩余缺口

已加入 CUI（各自都有 CHANGELOG 条目）：
- `cui_scroll_get`：读取滚动位置，用于虚拟化；`.user_dy` 是这一帧滚轮或滚动条造成的移动（区分用户滚动和程序滚动）。
- 滚动锚点 `cui_scroll_anchor`：滚动区里指定一个节点，它上方的内容变高变矮时，同一次布局里修正偏移，屏幕上不动；`cui_scroll_stick_end`：偏移贴在这次布局的内容末尾；`cui_scroll_jump`：不带动画的 `cui_scroll_to`。对话的虚拟化靠它们。
- `cui_input_preedit`：输入法组字串内联显示，已接 macOS、Win32、SDL2 和 X11。X11 先要 on-the-spot（`XIMPreeditCallbacks`），输入法不支持就退回 over-the-spot。
- `cui_selectable`：跨段落和 markdown 的文本选择与复制。
- 编辑器行号栏标记 `.line_marks`：用于 git 改动和评审批注。
- `cui_font_load_memory_face`：按序号加载字体集（`.ttc`）里的某个 face。
- `cui_missing_glyphs`：报告所有已加载字体都没有的字符，每个字符只报一次，由应用去找系统字体。
- 外部高亮 `cui_syntax_span`：代码块、编辑器用 `.spans`，diff 用 `.old_spans`/`.new_spans`，markdown 的代码块用 `.code_spans` 回调。
- 另外 13 种语言的内置高亮。
- 自绘标题栏 `cui_app_desc.custom_titlebar`（macOS：全尺寸内容视图、红绿灯位置、`cui_app_drag_window`）。视图不让 AppKit 拖窗口（`mouseDownCanMoveWindow` 为 NO，否则按在按钮上稍一移动就拖走窗口、放大的窗口还原），双击也交给应用；所以标题栏那一条里每个栏的空白处都要用 `ui_drag_area`（`chrome.c`）标出来，新加的顶栏照此做。
- 主题构建钩子 `cui_set_theme_builder`：应用的配色随深浅色切换一起动画。
- `cui_theme.syntax[]`：应用自己的语法颜色。
- `cui_font_set_plain_advances`：某个字体只按字形 advance 排版，不做字距调整，也不加 CUI 为自带字体调的按字号 tracking。SF Pro/SF Mono 开着它，文字宽度才和 Winc 一致（Winc 只对 emoji 整形）。
- `cui_app_desc.hidden` 在 macOS 上同时不进 Dock、不抢焦点（静默自测用）。
- `CUI_KEY_LEFT_BRACKET` / `CUI_KEY_RIGHT_BRACKET`：各后端都报告 `[` `]`，用于 ⌥⌘[ / ⌥⌘] 折叠。
- `cui_draw_text_slanted`：绕基线倾斜的文字（模拟斜体），预览标签的标题用它（Winc 的 0.25）。
- 调试构建里同一帧两个可交互部件 id 相同时，CUI 在 stderr 报一次（`cui: two interactive parts share id ...`，带两个矩形）：它们共用悬停和点击，一次点击会被两个都收到（侧栏的收起、展开按钮曾经同名，点收起又被展开）。同一帧里可能同时出现的按钮要用不同的 id 或 `cui_push_id`。
- 一帧之内，按键之后才到的修饰键变化留到下一帧生效（`late_mods`）：快速按 ⌘, 时 ⌘ 的抬起常和按键落在同一批事件里，原来这一帧看到的修饰键是 0，快捷键丢失（帧越慢越常见）。
- `cui_hovered_id`：这一帧鼠标下的可交互部件（按上一帧布局、裁剪和浮层命中），构建之前就知道；`ui_hovering` 用它，所以被滚动区裁掉或被标题、菜单盖住的行不再算悬停。
- `cui_theme.menu`（`cui_menu_look`）：菜单的行高、留白、宽度、分隔线、圆角、高亮色，以及 `instant`（开合和高亮不做动画）。ycode 用 Winc 的尺寸：行 24、上下 5、分隔线 9、无动画；高亮和列表行的悬停一样（2026-11-27 起不再是强调色底）。所有条目的颜色由 kit 的 `kit_item_color` 统一：悬停（以及菜单里指针和键盘共用的当前项）用 hover，选中或当前的一项用 selected（列表没有键盘时用 selected_unfocused），按下或打开着的按钮才用 selected_inactive；行画底色用 `kit_row_band`（卡片里，左右缩 8）或 `kit_item_band`（弹层里），不要自己挑颜色。菜单往下移时上一项多亮一帧的问题已修（`cui__menu_nav_lit`）。
- `cui_composer_opts.focus`：这一帧把键盘交给对话输入框（待验收栏的“继续”）。
- `cui_paint_overlay`：页面画完后、浮层之下再画一层，不参与命中；截断的行悬停时展开全文（`ui_reveal`）用它。
- `cui_input_opts.bare`：没有自己外框的输入框，嵌在应用自绘的框里（搜索框、查找框、命令面板、名字输入）。
- `cui_box.scale`：绕中心缩放绘制（命中跟着缩放，布局不变），命令面板放大进场用它。
- `cui_popover_anchor`：弹层按一个矩形定位，用于画在画布里的部件（状态栏的分支项）。
- 在鼠标处弹出的右键菜单按内容定宽，不再至少和被点的那一行一样宽。
- `cui_menu_look.check_left`：勾选标记放在菜单项左侧的一列（桌面菜单的做法）；用指针打开的菜单一开始没有高亮项（修复：原来第一项看起来像已选中）。
- 弹层裁掉放不下的内容，按锚点上下两侧的空间定高（修复：内容画到卡片外面）；右键菜单在被右键的部件上按下时关闭（修复：编辑器的菜单点编辑器不关）；`cui_popover_opts.menu` 让应用自己的按钮打开菜单样式的弹层；勾选列只在有勾选项的菜单里出现。
- 窗口失去焦点时菜单和弹层关闭（和在外面按下一样）；`cui_popover_keep_open` 让某个弹层保持打开。
- `cui_composer_opts.button_size`、`.round_buttons`：输入框的附件和发送按钮的大小，以及画成圆形。
- `cui_popover_opts.motion`：菜单样式的弹层在菜单外观是无动画（`instant`）时仍然淡入、放大、滑入；输入框的选择菜单用它。
- `cui_canvas_opts.unclipped`：画布的绘制可以超出自己的矩形（仍受外层裁剪），对话里展开的工具组用它画一条穿过条目间距的竖线。
- 输入框：`CUI_COMPOSER_PREV` / `_NEXT`（光标在首行按 ↑、末行按 ↓，给应用做历史）、`.caret_end`（光标放到末尾）、`CUI_COMPOSER_FOCUSED`（文字有键盘，⌘S 暂存用）、`.attachment_images`（附件块的缩略图）。
- 剪贴板里的图片和文件：`cui_app_clipboard_image`（PNG 字节；macOS 读 PNG/TIFF，Windows 读 “PNG” 格式或 CF_DIB 转 PNG（`cui__png_encode`，软件渲染器里那份 stb_image_write），X11 读 image/png；剪贴板上有文件时算没有图片，因为文件管理器会顺带放图标）、`cui_app_clipboard_files`（文件 URL、CF_HDROP、text/uri-list）；输入框在文本里按粘贴时报 `CUI_COMPOSER_PASTE`（文字照常粘进去）。SDL2、GLFW 报没有。

ycode 这边已做：
- 大文件：超过 1MB 的文本文件，core 只回 `FILE_LARGE`，不读内容；编辑器在自己的线程（`uv_thread`）里打开，期间显示转圈。不超过 64MB 的读进内存，可以编辑，磁盘上被原地改写也碰不到打开的文本；更大的只读，用 mmap 映射，磁盘上改动后重新打开（原地截断时，在重新打开之前读到被截掉的部分仍可能 SIGBUS）。1.3 GB、1677 万行的文件冷启动约 2 秒，不卡界面。超过 2MB 的文件不算代码块，所以没有折叠和粘滞行。
- 数据还没到时的过渡（不出现空白帧，也不突然跳出来；远程、网络慢时同样适用）：原来有内容可保留时（切换文件或线程），前 150 ms 先保留它（文件：`ui_editor_view_held` 画原来的文档，不接受输入；线程：标题换成新的，正文仍是上一个线程的对话，同时去取新线程末尾那一页），新内容在这段时间里到了就直接替换，超过 150 ms 才出骨架屏；原来就是空的（启动、恢复会话、第一次打开、列表还什么都没有）用 `KIT_AT_ONCE(since)`，骨架从第一帧就出来。骨架是 `kit_skeleton`（行）和 `kit_skeleton_box`（代码行加行号、文字行、用户消息的气泡），呼吸动画；骨架出现过的，内容到了在上面 120–150 ms 淡入。已经接上的地方：对话（索引没到时整块，正文没到的条目按它的形状和估计高度）、文件标签、编辑器自己的等待（大文件）、文件面板的预览、markdown 预览、文件树（根目录立即，展开的文件夹超过 150 ms 才出一行）、会话列表（core 的第一份列表到之前，以 `EV_HELLO` 为界）、输入框的 agent 名字（agent 目录到之前，不显示“No agent”）、Git 视图和分支卡片、diff 标签、快速打开、搜索（还没有命中时）。新的“第一眼就看得到、要等数据”的地方都要这样做，不用转圈或“Loading…”文字代替。自测场景 OPENFRAMES、SWITCHFRAMES 逐帧记录画的是什么（h 保留、s 骨架、c 内容、e 空白），`run.sh` 要求没有 e；STARTFRAMES 截下启动后的前十几帧。
- 长对话（`ui/views/chat.c`，设计第 15 节第 5 步）：UI 先拿到索引（`RK_ITEMS`），只构建视图上下各 1200 点里的条目，再多一屏的页（`RK_PAGE`，64 条一页，`model_items_window`）取来正文，离开的页释放正文（索引和量过的高度留着）；没量过的条目按索引里的字节数和行数估高；上一帧量过的条目在算位置之前先更新高度。滚动锚点取上一帧布局里第一个进入视图的条目，按它的位置推出 CUI 修正后的偏移，再决定构建哪些条目，所以上方的条目量出真实高度时屏幕不跳；在底部时用 `cui_scroll_stick_end` 跟随（打开线程、流式输出、条目量出高度都贴底，不再滑过整个线程）；只有用户往上滚（`user_dy < 0`）才停止跟随。跨未构建条目的选区复制不到它们（和以前一样，以前也只构建视图附近的条目）。自测场景 `YCODE_SELFTEST_LONG`（3000 条：打开在底部、跳到中间都有正文、忘掉上方高度后锚点不动、截断的工具输出取全文）。
- 窗格（`ui/views/panes.c`）：二叉分割树，最多 4 个；⌘\ 把当前标签拆到右边，把标签拖到窗格边缘 1/3 以内就拆分，拖到中间就移过去；分隔线 1 px、两侧各 3 px 可拖、每格至少 160；窗格空了就合并；树和每个标签所在的窗格随会话保存。第一行窗格的标签在顶栏里，其余窗格自己顶部一行。每个窗格有自己的编辑器实例（`ui_editor_use`）；没有焦点的窗格显示自己的文件，和有焦点的一样订阅它的 `RK_FILE`（只有超过 1 MB 的由编辑器自己的读取线程读入），线程标签显示该线程的对话（不带终端），diff 标签只显示占位，点一下才加载。标签放不下时只画一段（当前标签总在里面），滚轮换段，末尾的“⋯”菜单列出全部标签。
- 项目：单窗口多项目。**文件夹的东西按 root 定位，会话的东西按线程**（2026-11-26 去掉了“浏览线程”这个负 id 的假线程）：文件、保存、格式化、备份、替换、运行配置和 Git 的各个命令都带 root（`msg.h`：`thread` 字段放 root，和终端一样），Git 的工作区改动（`RK_CHANGES` / `RK_DIFFFILE` 第 0 轮）按 root，某一轮的改动仍按线程；文件标签只记 root 和路径（`ui_tab.root`），编辑器的文档、停放的文档按“root + 路径”区分，同一文件夹的几个会话打开同一个文件是同一个标签、同一份文档，删掉一个会话不关文件标签（文件夹没人用了才关）；没有选中线程时，文件、搜索、Git 视图和快速打开就是当前项目目录这个 root（`model_current_root`）。**新会话先是草稿**（2026-11-26）：“新会话”（⌘N、列表和项目行的 ＋、命令面板、分支卡片的新建工作树）只进入这个项目的草稿（`model_draft`：UI 自己的一个 `ui_thread`，id 0，`is_draft`；输入框、对话页照常用它），core 里什么都不建；发出第一条消息时 `CMD_NEW_THREAD` 带着这条消息（s2、s3）一起去，core 建好就当 prompt 执行，草稿随之清掉，不会留下空会话。A 里草稿是一个“新会话”标签（`TAB_DRAFT`，按项目目录的 root），C 里没有选中会话时会话页就是当前项目的草稿（`ui_shown_thread`），所以空页面也有标题栏和面板；列表里不加任何行（发出第一条消息、会话建好才出现）；点列表的项目行（箭头以外）进入这个项目：有正在执行的会话就是第一个，否则是它的空白页（草稿），项目组只有点行头的箭头才折叠；写了字的草稿随会话存档保存（按项目路径：文字、agent、是否 worktree）；草稿里的模式、模型、思考强度、速度是这个 agent 上次的会话报告的（core 记在数据库里，资源 `RK_AGENTOPTS`，键的 path 是 agent id；从没跑过的 agent 只能选 agent），在草稿里选了只记在草稿里，发第一条消息时作为 `CMD_NEW_THREAD` 的 s4 带过去（`t->want_config`），从第一轮起生效：Claude 驱动启动时带 `--permission-mode` / `--model` / `--effort`，Codex 在 `thread/start` 前放进会话，其余在会话第一次报告配置项时逐项 `set_config`（`state.c` 的 `apply_wanted`；ACP 驱动因此先置就绪再报告配置项）；编辑器“问 agent”在文件夹上没有会话时把引用放进草稿。自测要立即建会话用 `ui_create_thread`。标签、窗格和侧栏视图属于 root（项目目录或某个 worktree，`model_current_root`：选中线程的，否则当前项目的）：同一个 root 的线程共用一套，在它们之间切换什么都不变；窗口来到另一个 root（选了别的项目或 worktree 的线程、项目菜单）时，离开的那套存起来、来到的那套换回来（`session.c`），没来过的打开它最新的线程；都随会话保存（按文件夹路径存，root id 每次运行重新编号；第 2 版的按项目保存的读成项目目录；第 4 版起文件标签不记线程，每个 root 另存当时选中的会话）。返回 / 前进（macOS ⌃- / ⌃⇧-，其他平台 Alt+← / Alt+→，标题栏的 ‹ ›，命令面板）按显示过的标签跨 root 往回走，不跨运行保存。侧栏只有 文件 / 搜索 / Git 三段（⌘1–⌘3）；线程在侧栏底部的会话面板里（`views/threadlist.c`，A 预设；⌘0 开合，和文件视图的大纲叠在一起，上沿拖高度，收起时标题行仍显示几个等你、几个运行中）：最上面固定“等你”一组（有才显示），每行带着它在等的请求，悬停出现 agent 给的选项，在行上直接答复（`CMD_PERMISSION`），不切线程也不切 root；下面按项目分组，每组最新 5 条（选中的总在），多的“展开显示”。待答的请求随 `EV_SUMMARY` 来（seq、标题、选项、详情的开头 `YC_ASK_DETAIL` 字节），UI 不为它订阅条目。待验收（设计 4.6）：turn 结束时 core 在拍 checkpoint 的同一个任务里比较这一轮前后两个 checkpoint（`yc_job_turn_end`），改了文件就把这一轮记下（`yc_review`：轮次、文件数、+/-，存在 threads 行的 `review` 列，schema 3），随 `EV_SUMMARY` 的 s4 发出；行上标“待验收”和 +/-，标题行数“N 待验收”，点这一行打开那一轮的改动（A：Git 视图和 diff 标签；C：面板的 diff 标签），diff 标签上方是待验收栏（`gitview.c` 的 `review_bar`）：接受（UI 发 `CMD_REVIEWED`）、回退这一轮（只在 agent 能回退时出现，走原来的回退确认）、继续（回到线程，输入框拿到键盘：`ui_thread.want_focus`，CUI 的 composer `.focus`）；打开改动本身不算接受；下一轮开始、回退掉这一轮时 core 也清掉。线程在等审批时，输入框的位置换成审批卡片（`chat.c` 的 `ask_card`，和列表行同一份摘要数据，`ui_ask_options` 排好选项；第一行是种类图标和种类名（终端、编辑文件……，取自那条等审批的工具，没有就按标题推断），然后是 agent 给的理由，命令或路径放在代码块里，`ask_view_of` 按三个驱动各自的详情格式拆）：Esc 是拒绝，↵ 是允许一次，其余在 ▾ 里，键盘不在别的输入框、编辑器或菜单里时才生效；对话流里那一条只剩一行“等你答复”；草稿留着，答完输入框回来。工具行是“种类图标 + 时态文案 + 对象”（`chat.c` 的 `tool_phrase`：“正在读取 a.c” / “已读取 a.c”，运行中的命令“正在运行 make”、结束后只写命令本身；运行中文字上有扫过的高光，在行的绘制函数里自己画，不用 CUI 的 shimmer 节点）；种类是条目 text 里的 ACP kind，外加 ycode 自己的 `list`（Claude 的 Glob/LS，Codex 的 `commandActions` 是 listFiles 时）；Codex 的命令按 `commandActions` 归成读文件、列目录、搜索，标题变成 “Read: a.c”，认不出或混合的仍是 “$ 命令”；ACP agent 自己写的标题照原样显示。连续两个以上的工具调用折叠成一行：有正在执行的就显示那一条（和它自己的行一样），都结束后是汇总（“读取了 3 个文件，运行了 2 条命令”），展开后子行缩进一级、左边一条竖线连起来；turn 进行中对话末尾总有东西在动：思考和工具在自己的行里闪，流式文字本身就是进度，其余时候末尾是闪烁的“思考中”；没有条目的会话（草稿、还没开始的）中间是 agent 的标记和“你想让我们在 项目名 中构建什么？”（`idle_line`）；折起来时整组按一个条目排版（其余成员 `FOLD_HIDDEN`，不构建、不占间距），虚拟化照旧按条目。每一轮结束的地方（这一轮最后一个显示出来的条目下面）有一行“用时 2 分 13 秒 ——”（`turn_end`，靠左，不和下一轮的分隔线混；进行中的这一轮不画，计时在标题栏）：turn 结束时 core 把秒数记在这一轮用户消息条目的 status 里（用户条目本来不用 status，它随索引走，没取正文也有）。线程的更新时间来自 core 的 `threads.updated`（`EV_THREAD` 的 `i2`，Unix 分钟）。没有标签时显示开始页（Winc 的 draw_welcome）。布局有两个预设（设置“外观 > 窗口布局”，`PREF_LAYOUT`，命令面板“布局：IDE / 线程页”；新安装默认 C，自测和基准测试默认 A，因为它们是按 A 写的，C 的场景自己切过去）：A（IDE）是上面说的样子；C（线程页，`views/threadpage.c`，照 Codex 桌面版）的侧栏只有线程列表，中间是选中线程的对话（线程是页面，不开线程标签，`ui_tab_open_thread` 只改选中），旁边是按需打开的面板：这个 root 的文件和 diff 标签（线程标签藏起来）、侧栏的三个视图（⌘1–⌘3，`M.panel_view`）、什么都没有时的启动台；面板开着与否按 root 随会话保存，放大时取代页面，主区域窄于 900 时盖住页面；返回 / 前进在 C 里记的是线程页和面板里换的标签，别的 root 带回来的标签不算一步。激活某个线程打开的文件或 diff 标签时，如果当前选中的线程在同一个 root，选中不变（A、C 都是）。
- 停放的文档：窗格换文件或关闭时，文档"停放"在内存里（`editor.c` 的 `put_away` / `take_parked`，按放入顺序，最多 32 个）：有未保存改动的一定留下，干净的不超过 8 MB 也留下（满了先关最早的干净文档）。再打开那个文件时连同撤销记录、光标、滚动位置当帧就回来，停放期间磁盘上有了新版本（`RK_FILE` 的版本和停放时记下的不同）就合并进去；文件的副本还没到时编辑器照常显示停放的文档（`ui_editor_has`），所以切换标签不会空一帧。关闭标签也不会丢未保存的改动。备份（设计 14 节）：每 2 秒把有未保存改动的文档发给 core（`CMD_BACKUP_SAVE`），core 存到数据目录的 `backups/`（`core/fs/backup.c`，先写临时文件再改名）；编辑器从磁盘打开文档时取一次 `RK_BACKUP`，和磁盘不同就当成一次编辑放进去（显示未保存，撤销回到磁盘的版本），和磁盘相同就删掉它。保存、撤销回磁盘的内容、或干净地关闭文档都会删掉备份；崩溃和带着未保存改动退出都会留下它。
- 快速打开、命令面板和结果卡片是页面里的卡片，不是 CUI 弹层：在卡片外按下或窗口失焦时自己关（`picker.c` 的 `pressed_away`）。
- 命令面板：⇧⌘P，或快速打开里以 ">" 开头，命令表在 `picker.c`；编辑器的命令走 `ui_editor_run`。全局替换：搜索视图的替换框和 Replace all（`CMD_SEARCH_REPLACE`，core 逐文件写临时文件再改名；正则可用 $0..$9，$$ 是 $），打开着的文件按磁盘改动合并。按 hunk 暂存：diff 标签上方列出已暂存（HEAD 对暂存区）和未暂存（暂存区对工作区）的块，点一下由 UI 算出暂存区的新文本，core 用 `hash-object` + `update-index --cacheinfo` 写入（`CMD_GIT_STAGE`），不拼补丁；有暂存内容时提交只提交暂存的部分，否则像以前一样 `add -A`。
- 子 agent（设计文档第 8 节，做法比原设计轻：不建子条目）：Claude 的 `Agent`（旧名 `Task`）工具、Codex 的 `collabAgentToolCall`（只有 spawnAgent 占一行）是种类 `agent` 的一行“已委派：描述 · N 次工具”；子 agent 自己的工具调用（Claude 带 `parent_tool_use_id` 的消息，2.1.319 不开 `--forward-subagent-text` 也会转发）由 `yc_ev_tool_note` 记成父条目 text 里种类之后的一行一个（最多 `YC_SUB_LINES` 行），展开时先列出这些步骤再是它交回的报告；子 agent 在后台跑时工具结果会先回来（只说它启动了），驱动按 `task_started` / `task_notification` 让这一行保持运行中直到结束。Codex 的子 agent 是同一个 app-server 上的另一个线程：较新的 codex（2026-11-27 实测）在主线程里发 `subAgentActivity` 条目（`kind` 为 started / interacted / interrupted / completed，`agentThreadId` 是子线程，`agentPath` 是模型起的名字如 `/root/ls_ok`，没有任务原文，也不发 spawnAgent），较老的发 `collabAgentToolCall` spawnAgent（`receiverThreadIds`、prompt），两种都认；它的通知带着自己的 `threadId`：驱动只把主线程的通知当作对话（`on_notification` 开头按 `threadId` 分流），子线程的工具调用记成那一行的步骤、最后一条消息是它交回的报告、它的 turn 结束时这一行才结束，流式文字、token 用量、计划等一概不进对话（2026-11-27 之前不分流：几个 agent 的文字交错，主回复被切成一词一段，子线程的用量也盖掉了主线程的）；`tests/mock_codex.py` 是照 app-server 写的假 Codex（自测 `YCODE_SELFTEST_CODEXSUB`）。子 agent 的卡片（`chat.c` 的 `agent_card`）：行上是“已委派：描述 · N 次工具”，右侧是耗时和 token 数（`row_paint.meta`）；展开后最近 `AGENT_STEPS_SHOWN`（10）步画成和主对话一样的工具行（`step_phrase`：种类图标、时态文案），更早的收在“前面还有 N 步”后面，然后是按 markdown 渲染的报告。core 为每个线程记着这一轮的子 agent（`yc_thread.subs`，最多 `YC_SUBAGENTS`，下一轮开始时去掉已结束的；`sub_track` 记开始和结束时间，驱动用 `yc_ev_tool_tokens` 报 token：Claude 取 `task_progress` / `task_notification` 的 usage，Codex 取子线程的 `thread/tokenUsage/updated` 总数），随 `EV_SUMMARY` 的 blob 发出（`@seq \t status \t 开始 \t 结束 \t 步数 \t token \t 描述 \t 当前一步`，和后台任务同一块，有子 agent 行时后台任务里 agent 那种去掉）；结束时把用时和 token 写进这一行条目 text 的第一行（`agent \t 秒 \t token`），老卡片也有。输入框上方是一条“2 个子 agent 运行中 · 1 个后台任务”（`activity_bar`，取代原来的后台任务按钮），展开后每个子 agent 一行（描述、正在做的那一步、工具次数、耗时、token），点一行用 `ui_chat_reveal` 跳到它的卡片：展开它和它所在的折叠组，视图滚到它上方一点，连续几帧按量出的高度校正，卡片闪一下；标题栏的状态带着子 agent 数，点它也开合这一条。Claude 的 `task_notification` 有 summary 时，如果工具结果只是“Async agent launched”，就用 summary 当报告。子 agent 的完整对话（第 2 档）：core 为每个子 agent 建一个子线程（`yc_sub_thread`：threads 行带 `parent` 和 `parent_seq`，即父线程和那一行；它的任务是第一条用户消息；文件夹、分支、agent 同父线程），驱动把子 agent 的文字、思考、工具调用和输出用同样的 `yc_ev_*` 报进去（Claude：带 `parent_tool_use_id` 的 assistant / user 消息，Agent 工具调用时建；Codex：spawnAgent 新开的线程，只为主线程直接派出的建，子 agent 再派的只在那一行记步骤），它结束时 `yc_sub_thread_end`；子线程没有会话、不接 prompt、不能回退，删掉父线程时一起删。`EV_THREAD` 的 ver、seq 带着父线程和行，UI 把它们放在 `M.subs`，不进 `M.threads`（会话列表、选中、默认 agent 等都看不到它们），`model_sub_thread` 按“父线程 + 行”找。卡片展开后有“查看完整对话”，在对话右侧打开它（`sub_panel`，占 46%、至少 360，只读，同一套条目、分页、虚拟化，`items()` 在 "sub" 的 id 作用域里再用一次；它的用户消息上不画轮次分隔线）。`tests/mock_claude.py` 是照 stream-json 写的假 Claude Code（驱动可以离线测，`run.sh` 的数据目录里叫 mock-claude），自测 `YCODE_SELFTEST_SUBAGENT`（结束时删掉自己的会话：新会话沿用最新会话的 agent，别让后面的场景用上 mock-claude）。
- agent 和模型厂商的标志（设计文档第 3 节）：`third_party/lobe-icons`（MIT）里只放用到的单色 SVG，`tools/gen-brand-icons.py` 把路径展平成多边形生成 `src/ui/look/brandicons_table.c`（生成文件，不手改；`run.sh` 用 `--check` 检查），运行时 `look/brandfill.c` 按偶奇或非零规则填成遮罩（不依赖 CUI，`test_brandfill`），`icons.c` 的 `ui_icon_brand` 按尺寸缓存成纹理着色画出；`yc_brand_for` 按 agent id 或模型名认厂商。用在会话列表的行（原来的对话图标）和输入框的 agent 名字前；认不出的照旧。新加一个标志：把 SVG 放进 `third_party/lobe-icons/icons/`，重新生成，在 `yc_brand_for` 里加名字。
- 后台任务（设计文档第 9 节）：Claude 的 `background_tasks_changed`（整张表）、Codex 一轮结束时仍在运行的命令，驱动用 `yc_ev_background` 报成一行一个“id \t 种类 \t 描述”（最多 `YC_BG_TASKS`），随 `EV_SUMMARY` 的 blob 发出，agent 进程退出或会话关掉时清空；输入框上方一个“N 个后台任务 ▾”（`chat.c` 的 `background_bar`），列表里这个会话的行仍显示在跑。停止还没做（Claude 没有控制请求，Codex 的 `backgroundTerminals/terminate` 要开实验性 API）。自测 `YCODE_SELFTEST_BACKGROUND`（mock_claude 的后台 shell）。
- 粘贴图片（`composer.c` 的 `paste`）：在输入框里粘贴时，剪贴板上有文件就按路径附上（和拖进来一样）；有图片就把 PNG 字节交给 core（`CMD_ATTACH_IMAGE`，blob；UI 不写文件，R1），core 在 IO 车道按内容哈希存到数据目录 `attachments/`（先写临时文件再改名，同一张图只存一份），回 `EV_ATTACHED` 给路径，附到发起的那个输入框（线程，或草稿所在的项目）；驱动按路径把图片发给 agent，不用改。单张不超过 `YC_ATTACH_MAX`（20 MB），一条消息最多 16 个附件；`attachments/` 里写入超过 30 天的启动时删掉（老会话的附件卡片可能指向已删的文件）。读剪贴板和 TIFF 转 PNG 在 UI 线程上，大截图可能要几十毫秒，属于待改的例外；缩略图还没做（附件显示文件名）。自测 `YCODE_SELFTEST_PASTE`。
- 设置窗口和界面语言（见“架构约定”和上面的选型表）：通用（界面语言：跟随系统 / English / 简体中文，切换当帧生效）、外观（模式、动画）、编辑器（字号、粘滞滚动、选区空白、平滑光标）、文件（预览标签）、Agent（目录和重新查找）、终端（字号）、Git（单栏差异）、快捷键（只读列表，可搜索；改键尚未做）、关于。自测 `YCODE_SELFTEST_SETTINGS`（跑两次：第二次读到第一次存下的值）；自测里“跟随系统”的语言固定为英文，`YCODE_LANG` 可以指定。
- 层级缩进：分组（`kit_group`）下面的子行比组标题右移一级（`KIT_CHILD_INDENT`，和文件树一样 16），底色和标题的底色对齐；会话列表、分支卡片、Git 视图的工作树组都按这个画，新加带展开项的列表照此做。
- C 的面板按钮（`research/ycode-root与会话草稿设计.html` 4）：同一时刻每个入口只出现一次。面板关着时会话页标题栏是 文件 / 变更（待验收时带 +/-）/ 终端 / 面板开关；开着时只留面板开关（终端放在底部时终端按钮仍在标题栏）。面板栏是抽屉开关、标签（终端是其中一个标签 `ui_tabs_pseudo`，关掉只是收起，shell 照常运行；点别的标签切走时它留在标签栏，`M.panel_term_tab`）和紧跟在后面的 ＋、Markdown 文件的源码 / 分栏 / 预览（`ui_preview_modes`，和 A 的顶栏同一个）、放大、关闭；抽屉顶部右侧是 A 侧栏的同一个视图切换（`ui_view_switch`）选 文件 / 搜索 / Git。
- 组件层（`src/ui/kit/`，接口和例外清单在 `kit.h`）：`kit.c` 是自绘的部件（行的底色、分组标题、展开收起 `kit_fold_*`、输入框外框、文字按钮、小工具按钮、卡片、弹层），`controls.c` 是设置一类的控件（开关、步进器、分段控件、下拉选择、模态卡片 `kit_modal`、页里的分组和设置行 `kit_section`/`kit_setting_*`、页列表的行、搜索框、键帽、面包屑），`widgets.c` 把 CUI 的控件包成 ycode 的样子（文字的色调和字号、菜单 / 下拉 / 右键菜单、对话框、提示、分隔线、toast、转圈、徽标、空状态、输入框、Winc 的勾选框、图标按钮）。视图只用 kit；直接用 CUI 的只有布局（row、column、box、gap、scroll、virtual_list）、canvas 和 markdown、输入区、代码编辑器、selectable。`tests/run.sh` 会检查视图里有没有直接调用 CUI 控件。
- 快捷键表（`keys.c`，`UI_K_*`）：菜单、命令面板和提示里显示的快捷键都从这里取（`ui_keys`、`ui_tip`），macOS 显示 ⌃⌥⇧⌘，其他平台显示 Ctrl+Alt+Shift+。按键本身仍在起作用的地方处理。
- 编辑器的右键菜单（照 Winc 的分组）：转到定义、查找用法｜添加书签、删除书签、书签列表（⌘F3）｜格式化文档（⇧⌥F）、修复问题（还没有诊断，灰掉）｜剪切、复制、粘贴、复制引用（`path:10-12`，⇧⌥⌘C）｜“Ask the agent about this”（把选区带着路径和行号放进线程的输入框：文件所属的线程，否则选中的线程，否则项目最新的线程）、注释。没有选区时剪切、复制作用于整行。
- 书签（`text/bookmarks.c`，翻译自 Winc）：F3 切换，行号栏左侧有标记，⌘F3 在快速打开里列出（以 "*" 开头）；`yc_text_listen` 让书签跟着每次编辑（撤销也算）移动，删掉的行带走书签；关闭文件后在本次运行内保留。
- 格式化（`core/fs/format.c`、`formatters.c`）：按扩展名找本机装的格式化工具（clang-format、rustfmt、gofmt、ruff/black、prettier（项目自己的 `node_modules/.bin` 优先）、shfmt、zig fmt、stylua、swift-format、taplo），文本从数据目录的临时文件经 stdin 传入（`yc_run_stdin`），并告诉它文件的真实路径，所以项目的配置照样生效，项目里不写临时文件；结果作为一次编辑放进去，格式化期间改过文本就丢弃结果。
- 查找条的“只显示匹配的行”：开着时行只剩有匹配的那些（`row_of` / `line_of_row` 外加一层，折叠暂时不起作用），关掉或关闭查找条就恢复。
- 选区照 Winc：每行一块，相邻行的块相连，只有露在外面的角是圆角；选区里的空格画成点。
- 编辑器：多光标（⌥⌘↑↓、⌥ 点击、⌘D）、括号匹配、⌘/ 注释、粘滞行和折叠（`syntax/scopes.c`，⌥⌘[ / ⌥⌘]；折叠和展开有 160 ms 的动画：块下面的内容从首行后面滑上去，结束时才真正折叠，展开反过来）、光标滑动（设置菜单里的 Caret movement，默认关，同 Winc；只在主动移动时滑：方向键、点击、跳转，打字、删除、粘贴、撤销带来的移动直接到位（按 history 版本判断），否则光标落后于文字、前后跳）。行号栏的顺序是 行号 | 改动标记 | 折叠箭头 | 正文；行号栏和折叠块上是普通箭头指针，正文上是 I 形。
- 差异标签：默认左右双列（左 HEAD 或 turn 之前，右工作区），CUI 的 `cui_diff_view` split 模式，窄于 560 时自动退成单列；工具栏有路径、第几处改动、打开文件、上一处 / 下一处、上一个 / 下一个文件、双列 / 单列切换。
- 侧栏搜索（`searchview.c`，照 Winc 的面板）：查找框里有展开替换的箭头、Aa / ab / .* 开关和过滤；过滤展开“包含”“排除”（逗号分隔的 glob，`searchmatch.c` 的 `yc_search_path_ok`，`CMD_SEARCH` 的 s3）和“也搜被 git 忽略的文件”；结果按文件分组、计数胶囊、行号，悬停可从列表移除。
- Git 视图（`gitview.c`）：文件夹 / 分支一行；“更改”和“未跟踪的文件”两组，组和文件都有勾选框，只提交勾选的（`CMD_GIT_COMMIT` 的 s2 是路径列表），未跟踪的文件默认不勾选（同 Winc）；文件夹里还有别的 git 仓库时（`core/git/gitrepos.c`，资源 `RK_REPOS`，最多 4 层、32 个），当前仓库的改动放在带“Current”的仓库行下面（浅色底），有改动的其他仓库列出各自的文件（点开文件），没有改动的归在“Repositories without changes”，嵌套仓库不会出现在当前仓库的未跟踪文件里、也不会被提交；提交卡片上方是工作树一组（`git worktree list`：当前的、分支、未提交的改动，或“merged” / 领先几个提交）；悬停换成“打开”和“放弃更改”（`CMD_GIT_DISCARD`，未跟踪的移到废纸篓，先确认）；底部提交卡片有“修改上次提交”和“提交并推送”。改动列表和文件文本都是资源（见“架构约定”），列表变了按路径保持选中的文件；文件树的 git 字母不再每 3 秒轮询，由目录监视推送。
- 状态栏的分支（`branches.c`）：点开分支卡片，搜索或新建分支、拉取 / 推送 / 获取、新建工作树，本地 / 远程 / 标签三组（资源 `RK_BRANCHES`；`CMD_GIT_SWITCH`、`CMD_GIT_PULL`、`CMD_GIT_FETCH`）。
- 终端面板（`termpanel.c`）：A 里是内容区下面的独立卡片（侧栏保持全高），C 里是线程页旁边面板的一个标签（同一个组件，`M.panel_term`；显示与否一律走 `ui_term_show` / `ui_term_shown`，⌘J、标题栏、状态栏、启动台都打开面板里的终端，C 不画底部卡片，最大化用面板自己的 ⤢）；上方的缝拖动调高度（至少 96，编辑区留 120），最大化时取代内容区，可隐藏；终端属于 root（项目目录或某个 worktree），不属于线程：同一个 root 的线程共用这些终端，在它们之间切换时终端不动；没有项目或线程再用这个 root 时，core 结束它的 shell（`yc_term_reclaim`），UI 回收面板和模拟器（`ui_term_reclaim`）。每个 root 最多 `YC_TERMS` 个终端，最多 64 个 root 同时开着终端（再多就提示）；`CMD_TERM_*` / `EV_TERM_*` 的 `thread` 字段放的是 root，i3 是终端序号，seq 是 UI 给的代号（旧 shell 的退出不会落到新终端上）；颜色跟随主题（文字、背景、16 个 ANSI 色）。拆分：一个标签里最多并排 4 个终端，各有一条带名字和关闭按钮的窄条。
- 运行配置（`core/term/runconfig.c`，照 Winc）：`.ycode/run.json`（`configurations`：name、command、args、cwd、env，允许注释），没有这个文件时从项目根目录的文件识别（Node、Rust、Go、Python、Zig、CMake、make、just；Winc 还认的其他种类没有做）。标签栏右侧选配置、运行 / 再次运行、停止；每个配置一个标签，再次运行替换它，结束后保留输出。命令来自仓库，不可信：第一次运行前和命令、目录、环境变量改动后都要确认，同意过的（哈希）随会话保存。“Edit run configurations…”没有文件时按识别结果写一个再打开。`yc_pty_open` 可以不开交互 shell，而用 shell 执行一条命令（`$SHELL -l -c`，Windows 用 PowerShell 的 `-Command` 或 `cmd /d /c`）。
- Markdown 预览（`mdpreview.c`）：正文最宽 880、居中；左侧大纲指示条，停留 200 ms 展开标题列表（160 ms），点击滚到标题并闪一下，图钉钉在正文左侧。文字取编辑器的当前文本（`ui_editor_live_text`：按 history 版本拼成一块，没保存的修改也在），没有文档时才用文件的副本；分区按版本算一次，不每帧哈希。分栏时和源码同步滚动：锚点是 CUI 报告的顶层块（`cui_markdown_blocks`：块的首字节和上一帧的位置），块之间按行插值；谁被人动了谁带头（预览被滚动后 0.3 s 内带头，连它的滑动一起跟），另一边无动画地跟上，跟上的结果下一帧当作新的基准，不回头带对方（自测 MDSYNC、MDSPLIT）。图片：单独成段的图片（CUI 的 `cui_markdown_opts.image`）按 Markdown 文件所在目录解析路径（`base/util.c` 的 `yc_path_resolve`：%xx、?#、`.`/`..`，出了文件夹、URL、data: 不显示，照旧是替代文字），资源 `RK_IMAGE`（core 在 IO 车道读文件（最多 20 MB）、用 `media/image.c` 解码 PNG/JPEG、按需要的像素缩到 512/1024/2048，发 RGBA），UI 的 `look/pictures.c` 做成纹理后把像素从注册表拿走（`ui_res_take`），最多 64 张、96 MB，按最近使用淘汰；按文件里的像素当点数显示，不超过正文宽；等的时候是骨架，失败显示替代文字和原因（自测 MDIMAGE，`fuzz_image`）。行内的图片和网络图片还不显示。```mermaid 里以 `mindmap` 开头的画成思维导图（`views/diagram.c`：一张画布，根节点用强调色，分支按项目徽标的色相分色，曲线连接；按源码缓存 8 张布局；比正文宽时缩小到 0.6，再宽就横向滚动），预览和对话的代码块都走它（CUI 的 `cui_code_block_fn` 返回 false 时用 CUI 自己的代码块）；别的 Mermaid 图照旧显示代码（自测 MDMINDMAP，`fuzz_mindmap`）。
- 动画：文件树、Git 分组、会话分组、搜索结果的文件分组、大纲、分支卡片的展开收起（`kit_fold_*`，160 ms），箭头随之转动；侧栏和终端面板的打开和关闭（宽度、高度，160 ms）；终端（A）和面板（C）的最大化和还原（160 ms：变大的那块尺寸跟着走，被挤走的那块按原尺寸排版、裁掉，到头才不构建；自测 TERMTABS、LAYOUTC 数中间帧）；新标签长出来、点关闭的标签收窄消失（150 ms）；状态栏变化的项淡入；⌘P 放大淡入、淡出；预览模式按钮出现时淡入。预览标签的名字颜色浅一级，不用斜体。侧栏宽度可拖动（260 到窗口宽减 320）。
- 终端 Kitty 图片：用 Wuffs 解码（见上表），解码后的图片存储限制为 64MB。
- 系统字体（`ui/look/fonts.c`），做法和成熟 GUI 一样：逐字符动态回退。CUI 内置字体只有拉丁字母。
  - **启动时**装一个中文字体，作为所有文字角色的 fallback：常规字重给 Body 和 Mono，中等字重给 Medium 和 Display。按系统语言选简体、繁体或香港字形。候选：macOS 是 PingFang → Hiragino Sans GB → STHeiti；Windows 是微软雅黑/正黑 → 宋体/细明体；Linux 用 `fc-match -s` 的排序，没有 fontconfig 时找 Noto Sans CJK 和文泉驿。`YCODE_CJK_FONT` / `YCODE_CJK_FACE` 可以手动指定。
  - **其他文字按字符加载**：CUI 用 `cui_missing_glyphs` 报告缺字，`ui_fonts_frame` 在每帧构建之前问系统哪个字体有这个字并加载。macOS 先用 `CTFontCreateForString`，再查 cascade list；Windows 用按文字排好的自带字体表（DirectWrite 的头文件只有 C++ 版）；Linux 用 `fc-match -s :charset=<cp>`。最后都用 `ui/look/fontface.c` 读 cmap 确认真有这个字。CUI 找字时会试所有已加载字体，所以这些字体不用挂 fallback；它们只有常规字重。
  - 限制：最多 32 个 face；每帧最多查 32 个字、30 ms，查不完的下一帧继续。第一次遇到新文字的那一帧会慢 10–20 ms（ASan 调试构建）。
  - 字体文件用 mmap 映射，不读进内存，系统字体集有 20–80 MB。
  - `ui/look/fontface.c` 按 PostScript 名在 `.ttc` 里找 face，跳过 stb_truetype 画不了的格式：CFF2、彩色位图（sbix、CBDT），以及**苹果私有的 `hvgl` 轮廓：macOS 的 PingFang UI 字体集（CoreText 常常返回它）就是这种格式**，只有可下载的 `PingFang.ttc`（CFF）能用，没有它时退到 Hiragino Sans GB。
  - CUI 默认不做文字整形：希伯来文、阿拉伯文从左往右排，泰文、天城文等的组合符号不定位（会画成带虚线圈的占位符）。CUI 有实验性的 `CUI_TEXT_SHAPING`，只支持静态的 RTL 行。
- 语法高亮（见上表）。Winc 的词法器有两处已知怪癖，照原样保留以和 Winc 显示一致：token 偶尔乱序，插值在行内没闭合时只推算状态和完整切分的结果不同（见 `tests/fuzz/fuzz_syntax.c` 的注释）。

**已知问题（已记录，待修；设计和顺序见 `research/ycode-root与会话草稿设计.html`）**
- 会话列表的层级看不出来：项目标题下的会话行没有缩进，和项目行左边对齐，看起来是同一级（2026-11-26 用户截图）。应当像文件树那样按层缩进；带展开项的列表大概都有这个问题，比如状态栏分支卡片里的分组，修的时候一并检查。
- `cui_tests` 的 6 条下拉选择失败（见上面“构建与测试”）。
- C 的会话页标题栏和面板栏有两组重复的 文件 / Git / 终端 按钮，要重新设计。

| 剩余缺口 | 计划 |
|---|---|
| GLFW 的输入法仍在输入法自己的窗口里组字 | GLFW 没有相应 API，不做 |
| 希伯来文、阿拉伯文、泰文、天城文等需要整形的文字显示不对 | 字形都有了，缺的是 CUI 的整形（bidi、组合符号定位）；`CUI_TEXT_SHAPING` 是实验性的，还没在 ycode 里打开 |
| PDF、Office、Mermaid 无法预览 | 用“用系统应用打开”兜底 |
| Windows 和 Linux 没有实际运行过 | 只做过交叉语法检查；npm 的 `.cmd` 脚本还不支持（BatBadBut，见“平台陷阱”） |
