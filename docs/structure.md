# 技术选型、分层和目录

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 当前选型

| 用途 | 选择 |
|---|---|
| 事件循环、管道、定时器、子进程（POSIX） | libuv（MIT，C11）。Tier 1 平台：Windows 10+（VS2017+）、macOS 11+、Linux（内核 4.18+、glibc 2.28+）。因此 Windows 最低版本为 10。**本地改动一处**（2026-12-02，L5）：`uv.h` 和 `src/win/process.c` 加了 `uv_win_spawn_job`，下一次 `UV_PROCESS_DETACHED` 的 `uv_spawn` 在进程还挂起时把它放进给定的 Job（agent 启动的东西逃不出 Job）；改动处都标着 “ycode's change”，更新 libuv 时要带上 |
| PTY | 自己写一层：POSIX 用 `forkpty`/`openpty`；Windows 用 ConPTY（`CreatePseudoConsole`，需要 Win10 1809+），用 `CreateProcessW` 加 `PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE` 启动。libuv 不支持 PTY，`uv_spawn` 也不能挂接伪控制台 |
| JSON | yyjson（MIT，C89）。逐行的 JSON-RPC 用 `YYJSON_READ_STOP_WHEN_DONE` 解析 |
| 持久化 | SQLite amalgamation，开启 WAL。数据库固定放在本地用户目录（WAL 不能放在网络文件系统上） |
| 语法高亮 | **`third_party/ybase/src/syntax/`：Winc 的 winc-syntax 翻译成的 C**（67 种语言，表驱动的逐行词法，4 字节行首状态）。语言表 `lang_table.c` 由 `tools/winc-syntax-langs.py` 从 Winc 的 Rust 源码生成，不要手改。`tests/unit/test_syntax.c` 是差分测试：`tests/unit/data/syntax/expected.txt` 由 Winc 原版（`tools/winc-syntax-dump`）生成，要求逐 token、逐状态一致；改词法器后必须仍然零差异。UI 线程同步着色（`ui/look/syncolor.c`：token 转成 CUI 的 `.spans`，颜色来自主题），文件预览、diff 和聊天代码块都走它；代码块的结果按语言和代码的 hash 缓存在 read model 里。tree-sitter 已移除（2026-11-24），app 从 22 MB 降到 3.9 MB |
| 终端 VT 解析 | **libghostty-vt `vt-1.0.1`**（MIT，C ABI）。`tools/build-libghostty-vt.sh` 用 `tools/` 下的 Zig 0.17.1 编译，再把头文件和 `.a` 放进 `third_party/libghostty-vt/`；CMake 只链接这个 `.a`。更早的 revision（如 `3ff6d08`）需要 Zig 0.15.2，而 Zig 0.15.2 在 macOS 26 上连 hello world 都链接不了，所以不用。**必须加 `-Dsimd=false`**：开 SIMD 会引入 C++ 的 Highway 和 simdutf；关掉后只依赖 libc。它内置 Wuffs（Apache-2.0，已接受）解码 Kitty 图片的 zlib 数据。静态库 11.6 MB（归档文件，不是链接增量）。由它负责终端状态、回滚区、Kitty 键盘和图形协议；`src/ui/term/term.c` 用 `cui_canvas` 逐格绘制。|
| 终端里的 PNG（Kitty 图片） | **Wuffs**：直接用 `libghostty-vt.a` 里已有的那份实现。`third_party/wuffs/` 只放同一 commit 的头文件，`src/ui/term/png.c` 只包含声明。原计划用系统解码器（ImageIO、WIC），后来放弃：fuzz 发现 ImageIO 解码截断或损坏的 PNG 时会在 CoreGraphics 里泄漏，每张约 4 KB；Wuffs 为不可信输入而写，三个平台用同一套 |
| 签名校验 | **Monocypher 4.0.3**（BSD-2-Clause / CC0，`third_party/monocypher/`，单独的 C99 目标、不开警告）：只用 Ed25519 校验和 BLAKE2b，验 minisign 签的更新清单（`core/update/manifest.c`，`docs/releasing.md`）。说明在 `third_party/monocypher/README.ycode.md` |
| 二维码 | **qrcodegen 1.8.0**（Project Nayuki 的 C 版，MIT，`third_party/qrcodegen/`，单独的 C99 目标 `ycode_qrcodegen`、原样不改）：设置页分享码的二维码（`ui/views/remoteview.c`）。说明在 `third_party/qrcodegen/README.ycode.md` |
| 压缩 | **zstd 1.5.7**（BSD，`third_party/zstd/`，上游脚本生成的单文件 `zstd.c`；单独的 C99 目标、不开警告）：用量统计读 Codex 压缩过的旧会话（`*.jsonl.zst`）；远程连接的帧压缩（第 9 批，2026-12-14 起压缩部分也编进来）。说明和更新方法在 `third_party/zstd/README.ycode.md` |
| 解压 .xz | **XZ Embedded**（0BSD，`third_party/xz-embedded/`，tag `v2024-12-30`，只有解码器，带 x86 和 ARM64 的 BCJ 过滤器、CRC64；单独的 C99 目标、不开警告）：给 SSH 主机的构建以 `ycoded-<机器>.xz` 发布（xz -9e 加可执行文件过滤器，比 zstd -22 小约 10%，而且几乎每台 Linux 都有 `xz` 能在主机上解），本机下载后解一次核对，主机没有能解它的 xz 时在本机解开再传（`third_party/ybase/src/media/unxz.c`，`docs/remote.md` 的“主机的构建”） |
| Git | 以子进程调用 `git` 和 `gh` CLI |
| 界面文字（i18n） | **自己写的 Fluent 子集**（`src/ui/lang/`，照 Winc 的 winc-i18n）：文案在 `locales/<语言>/*.ftl`（en-US 是源语言，zh-CN 缺的条目显示英文），`tools/gen-i18n.py` 生成 `tr_table.c` 和 `tr_ids.h`（不要手改；改了 `.ftl` 就重新生成，`run.sh` 用 `--check` 检查）。代码里 `TR(id)` 取静态文本，`TRF`/`TRS` 代入变量（`TS` 字符串、`TN` 数字，数字参与 `[one]`/`[other]` 复数选择），`$platform` 总是可用。查找是数组下标，每帧不分配。界面上不再写英文字面量 |

- 纯 C 带来的内存安全风险用这几样手段兜住：按生命周期分配的 arena；用“指针 + 长度”的切片表示字符串；开 ASan/UBSan 的调试构建；对所有解析外部输入的代码做 fuzz（`tests/fuzz/`：agent 输出分帧、四个驱动、git `-z` 输出、语法词法（`fuzz_syntax`）、用户的语言文件和它们拼出的语言（`fuzz_synlang`）、全局搜索的匹配（`fuzz_search`，含正则）、带捕获组的正则引擎（`fuzz_rx`）、大纲的符号提取和代码块划分（`fuzz_symbols`）、转到定义和查找用法（`fuzz_definition`）、文档文本的编辑和撤销（`fuzz_text`）、字体文件的 face 查找、终端字节流、运行配置（`fuzz_runconfig`：`run.json` 和用来识别命令的项目文件）、导入的会话文件（`fuzz_import`：Claude Code 和 Codex 自己存的 jsonl）、图片解码和 Markdown 里的图片路径（`fuzz_image`）、Mermaid 图（`fuzz_mermaid`：每种的解析和排版；思维导图另有 `fuzz_mindmap`）、MCP 服务的 HTTP 请求（`fuzz_http`）、供应商 API 的模型列表和列表地址（`fuzz_models`）、agent CLI 的会话日志里的用量（`fuzz_usage`））。

## 目录

`src/` 按层分目录，**每层只能 include 它下面的层**。`tools/check-deps.sh` 会检查这一点，`tests/run.sh` 也会跑它：

| 层 | 目录 | 内容 | 可以依赖 |
|---|---|---|---|
| 基础 | `third_party/ybase/src/base/` | 字符串、`yb_buf`、路径、数据目录、按 UTF-8 字符边界截断（`yb_utf8_cut`、`yb_snprintf`，`util.c`）；耗时直方图和慢路径追踪（`hist.c`）；存盘的登录 shell 环境的格式（`envfile.c`）；最小的 protobuf 读取（`pb.c`）；SHA-256 和 HMAC（`sha256.c`）；版本号的解析和比较（`version.c`） | 只有 libc |
| 纯库 | `third_party/ybase/src/text/` | 编辑中文档的文本（piece tree，可挂一个编辑监听）、撤销事务、缩进识别、书签、模糊匹配（`fuzzy.c`）；搜索匹配（`searchmatch.c`：字面量或正则逐行匹配，以及 Include/Exclude 的 glob）；gitignore 语法的模式（`ignorepat.c`，工作树的 `.worktreeinclude`）；git 打印的路径（`gitpath.c`：带引号的解开，`check-ignore` 的输出对回问的路径，文件树置灰用）；带捕获组、不回溯的正则引擎 `rx.c`（Pike VM，Rust regex 语法的子集：命名组、惰性量词、`{m,n}`、`\b`、`(?i)`、类相减），大纲、转到定义和搜索的命中位置都用它；老的 `regex.c` 只判断是否匹配。不碰线程，不读文件 | base |
| 纯库 | `third_party/ybase/src/syntax/` | 语法词法（翻译自 Winc，见上表）、符号、作用域、转到定义、文件内检查、补全列表的上下文（`suggest.c`） | base、text |
| 纯库 | `third_party/ybase/src/diagram/` | Mermaid 图：每种解析并排版成一个场景（`scene.c`：框（各种形状）、线（端点标记、虚线、平滑或 Bezier）、文字、扇形，按角色给颜色，池子有上限、超了就截断）。`mermaid.c` 认种类、分派；`dparse.c` 是共用的行和文字处理（注释、front matter、引号、`<br>`、`#quot;`）；`layered.c` 是分层图布局（Sugiyama：断环、分级、长边加点、按重心扫减少交叉、子图成员在每级相邻且其他框不进它的范围、坐标松弛、TB/BT/LR/RL、边在框的轮廓处出入并在同一侧分开），流程图、类图、状态图、ER 图用它；各种类一个文件：`flowchart.c`、`sequence.c`、`class.c`、`state.c`、`er.c`、`gantt.c`、`pie.c`、`journey.c`、`timeline.c`、`gitgraph.c`，思维导图是 `mindmap.c`（自己的左右整齐树）。文字尺寸由调用方量（`yb_dmeasure`），画法在 `ui/views/diagram.c` | base |
| 纯库 | `third_party/ybase/src/media/` | 图片解码（`image.c`：PNG、JPEG，用 libghostty-vt.a 里的 Wuffs；按比例缩小）。core 的 `RK_IMAGE`、终端的 Kitty 图片、粘贴图片的缩略图都用它 | base |
| 契约 | `src/proto/` | core 和 UI 之间的全部约定：`msg.h`（EV_*/CMD_* 和它们用到的枚举）、`msg.c`（`yc_msg` 和队列）、`wire.c`（帧和字节流读取）、`route.h`（每种事件发给谁）、`link.h`（UI 连接 core 的唯一入口，两种实现：`core/core.c` 的进程内、`ui/link_socket.c` 的本机套接字；`link.c` 只编进 app） | base |
| 平台 | `third_party/ybase/src/os/` | 所有因平台而异的代码，每种能力一个头文件。两边都用的：`fs`（写盘、建文件夹、删除、链接，一种写法，`docs/design/os/fs.md`）；core 用的：`proc`、`pty`、`env`、`trash`、`volumes`（这台机器的盘符和卷，远程窗口添加项目时的侧栏）、`win32`、`memzone`（按生命周期的内存：大块直接映射，释放即还给系统）；UI 用的：`wake`（跨线程唤醒、Dock 徽标、任务栏闪烁）、`sysfont`（启动时的中文字体、按字符找字体）、`filemap`。实现按后缀分：`_posix`、`_win`、`_mac`、`_x11`、`_fc`、`_other` | base |
| 服务端 | `src/core/` | core 线程（libuv 事件循环）：`core.c`、`state.c`、`store.c`，以及 `agent/`（agent 目录、ACP 传输、四个驱动）、`git/`、`fs/`（文件、备份、搜索、格式化）、`term/`（shell、运行配置）、`usage/`（用量统计：日志解析、`usage.db`、索引、查询，第 13 批）。各文件的分工见 `src/core/core_internal.h` 开头的表 | base、proto、text、syntax、media、os；**不碰 ui，也不碰 CUI** |
| 客户端核心 | `src/client/` | 桌面窗口和手机应用共用（第 17 批，`docs/design/mobile/mobile.md`）：资源的副本（`res.c`）、经 libnpf 连远程 core（`link_npf.c`）；只依赖 base、proto、text、syntax、os，不碰 core、ui、CUI |
| 客户端 | `src/ui/` | UI 线程：read model（`model.c`）、用户操作（`actions.c`，一律变成 CMD）、会话、快捷键、设置（`settings.c`）；`lang/`（界面文字）、`look/`（字体、着色、主题文件、交给 YKit 的东西）、`layout/`（布局：每个布局的行为和几何树；第 14 批）；视图共用的组件、配色、线条图标、动画、分栏和区块在 YKit（`third_party/ykit`）、`views/`（窗口的各个部分）、`editor/`、`term/`（终端模拟器和面板）、`test/`（自测和基准）。各文件的分工见 `src/ui/ui_internal.h` 开头的表 | base、proto、text、syntax、media、diagram、os、CUI；**不碰 core** |

- 新文件放进它所属的层和子目录，同时更新这一层的文件表（`core_internal.h` 或 `ui_internal.h`）和 `CMakeLists.txt` 里这一层的列表（`YC_*`）。两边都要用的代码往下沉到 base、text 或 proto，不要让 ui 去 include core，反过来也一样。
- 一个子目录只放一个领域的代码（`os/` 例外：文件按“能力_平台”命名，平铺即可）。一个文件超过 2000 行左右时按职责拆开，现有超过的（2026-12-03）：`ui/test/selftest.c`（约 1 万行）、`ui/views/chat.c`、`ui/editor/editor.c`、`syntax/lexer.c`（翻译自 Winc，要和原版零差异，拆只能按语言族原样切分）；`core/core.c`、`ui/model.c` 接近上限。
- 构建时生成、不进版本管理的：`official_platform.c`、`whatsnew_data.c`（`changelog/*.md` 编进程序，`docs/releasing.md` 的“更新内容”）。
- 生成的文件（`syntax/lang_table.c`、`ui/look/filekinds_table.c`、`ui/lang/tr_table.c`、`ui/lang/tr_ids.h`、根目录的 `THIRD-PARTY-LICENSES.txt`）不要手改。
- `tests/`：`run.sh`（回归）、`unit/`（不需要 UI 和 agent 的单元测试，`ycode_unit`，目录里的 `*.c` 自动编进去）、`fuzz/`（fuzz target、种子语料、替换 agent 进程的 `fake_rpc.c`）、`mock_acp.py`、`bench.sh`、`pixel/`。
- `third_party/cui`：UI 库（上游 https://github.com/yappologistic/CUI，MIT），git submodule，指向 fork `yaibest/CUI` 的 `yaibest` 分支（2026-12-20 前叫 `ycode`）（上游 1.4 的 `e0124ea` 加 ycode 的提交，ycode 当初 vendored 时的历史拆出来接在后面，2026-12-19）。修改前先读并遵守 `third_party/cui/CLAUDE.md`：组件提纲、截图逐字节一致、soak 指纹、CHANGELOG。ycode 加的改动记在 `third_party/cui/README.ycode.md`，每加一项改动同步更新它。改完推到 fork，再提交 ycode 里的指针。
- `third_party/ybase`：无界面的底层（`yaibest/ybase`，Apache-2.0，2026-12-20 第 18 批从 ycode 的 `src/base`、`os`、`text`、`syntax`、`media`、`diagram` 拆出，名字改成 `yb_` / `YB_`，旧名到新名的对照在 `tools/renames/ybase.map`；设计 `docs/design/libs/libs.md`）：ycode 和 YRemote 共用。target 是 `ybase`、`ytext`、`ysyntax`、`ydiagram`、`ymedia`、`yos_files`、`yos`、`yos_desktop`；ycode 给它 `uv_a`、`yyjson`、`ycode_xz`、Wuffs 的头文件和 `ghostty_vt`、CUI 的 `stb_image_write.h`，ASan 或 fuzz 的编译选项经 `YBASE_COMPILE_OPTIONS` / `YBASE_LINK_OPTIONS`（`CMakeLists.txt`）。它不认识任何程序：ycode 的名字（`~/.ycode`、`YCODE_*`、`dev.ycode`）在 `src/proto/app.c` 的 `YB_APP`。core 的车道表在 `src/core/lanes.c`（`os/sched.h` 的 `yb_sched_init` 接受程序自己的车道）。它的单元测试（35 组）、22 个 fuzz target 和规则检查在它自己的仓库里：`third_party/ybase/tools/check.sh`；ycode 的 `tools/fuzz.sh` 默认也跑它的 fuzz。
- `third_party/yagent`：agent 核心（`yaibest/yagent`，Apache-2.0，2026-12-20 第 18 批第 3 步从 `core/llm`、`core/agent` 的 acp / jsonl / tooldetail / acp_meta / modelmeta、`core/mcp/mcplib`、`client/toolrow` 拆出，名字改成 `ya_`，对照在 `tools/renames/yagent.map`）：target `yagent`（模型 API、JSON-RPC、MCP 库、工具细节、模型元数据）和纯的 `yagent_present`（工具行，手机只编它）。它只依赖 ybase；core 启动时把 `ya_rpc_backlog` 设成 `yc_clients_backlog`（B7 的背压）。它的 5 组单元测试、6 个 fuzz target 在它自己的仓库：`third_party/yagent/tools/check.sh`；ycode 的 `tools/fuzz.sh` 默认也跑。
- `third_party/ykit`：组件层（`yaibest/ykit`，Apache-2.0，2026-12-19 从 ycode 的 `src/ui/kit`、`layout/split`、`layout/stack` 和 `look/` 里的主题、图标、动画、文字适配拆出，名字不变）：ycode 和 YRemote 共用。它只依赖 CUI；ycode 给它的文字、快捷键、厂商标志、语法配色和内置 IDE 主题经 `kit_host`（`src/ui/look/kithost.c`）。
- `third_party/libnpf`：网络库（上游 https://github.com/wanghengwen/libnpf，MIT），git submodule，指向 fork `yaibest/libnpf` 的 `yaibest` 分支（2026-12-20 前叫 `ycode`）：上游 0.9.28（`c2424441`）加 ycode 的改动，每项一个提交（原来的 `patches/0001…0009`），说明在它的 `README.ycode.md`。
- `sources/t3code`：只用来参考设计，不复用代码，也不对接它的私有 RPC 协议。设计编排、provider、checkpoint 之前，先读 `sources/t3code/docs/internals/` 里对应的文档。
- `sources/Winc`：Rust 写的编辑器，钉在标签 `ycode-apache-base`（`ad6d8bf`，2026-11-24，Apache-2.0）。上游从 `be2eb96c`（2026-11-28，版本 0.2.0）起是 GPL-3.0-or-later，**只能用这个提交及之前的代码**，不要 pull；`git branch --unset-upstream` 已经去掉了跟踪，重新克隆时用 `git checkout ad6d8bf`。ycode 的 UI、编辑器和高亮以它为样本，**可以借鉴，也可以翻译成 C**。每处引用都要致谢：翻译的文件开头写 `/* Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/<路径>, Apache-2.0. */`，只借了常量或片段的在旁边注明出处，并更新根目录的 `NOTICE`。界面上不出现 Winc 的名字、图标和主题名。复刻阶段 UI 照 Winc 逐像素对齐过（参考图和标准见 `research/ycode-ade-设计.html` 第 8 节）；那个阶段已结束，之后的界面改动不再要求和 Winc 一致。
- `third_party/`：依赖（CUI、libnpf 是 submodule；libuv、yyjson、SQLite、zstd、XZ Embedded 的解码器、Monocypher、libghostty-vt、wuffs 头文件）。`tools/` 放构建、vendoring、检查脚本（`check-deps.sh`、`check-cross.sh`）、fuzz 脚本和 Zig 工具链。
- `research/`：调研报告（本地 HTML）、`bench/`（测试程序和测量脚本）、`notes/`（报告的 Markdown 原稿和资料）。ADE 的总体设计：`ycode-ade-设计.html`；**界面形态（A、C 两个布局预设，标签、窗格、终端按 root）和落地顺序：`ycode-界面形态.html`**；**接下来的五件事（去掉浏览线程按 root 定位、会话草稿、没有会话时的面板、标题栏和面板按钮、层级缩进）：`ycode-root与会话草稿设计.html`**；**异步资源层、调度、流控和远程就绪的设计：`ycode-异步资源设计.html`**；**对话页优化（agent 能力抽象：思考强度、速度档；工具行、子 agent、后台任务、粘贴图片）：`ycode-对话页优化设计.html`**；竞品差距和补齐顺序：`ycode-竞品差距与借鉴.html`（2026-11-27）；Winc 调研：`ycode-ade-winc调研.html`；Winc 参考截图：`winc-ref/`；主报告：`cui-agent-desktop-research.html`；协议、依赖、平台方面的核实结论：`纯C Agent 桌面应用深度调研.html`。
- 根目录只放构建入口和文档。构建输出都在 `build*/` 里，本地草稿（问题截图等）放在 `tmp/`，两者都不进版本管理。

## 更新依赖

- 加或换依赖后跑 `tools/gen-third-party-licenses.py`（新库加进它的 `PARTS`），更新 `THIRD-PARTY-LICENSES.txt`。`libghostty-vt.a` 里还编进了 Zig 的 compiler_rt 和标准库、uucode（含 Bjoern Hoehrmann 的 UTF-8 解码器）、Wuffs，它们的许可证在 `third_party/libghostty-vt/licenses/`，由构建脚本一起复制。
- 更新依赖：`tools/build-libghostty-vt.sh`（换 libghostty-vt 时，把它 `pkg/wuffs` 锁定的 `wuffs-v0.4.c` 也复制到 `third_party/wuffs/`；Linux 的库是不链 libc 编的，Wuffs 的胶水导出弱符号 `calloc`（总是 NULL）和 `free`（什么都不做），静态链接时它们盖过 glibc，ycode 一启动就 abort；脚本对 Linux 的 `.a` 用 objcopy 把这两个改名，需要 `llvm-objcopy` 或 `objcopy`）；Winc 的文件类型表（`theme/kinds.rs`）更新后跑 `tools/winc-file-kinds.py` 重新生成 `src/ui/look/filekinds_table.c`（不要手改）；Winc 的语言表更新后跑 `tools/winc-syntax-langs.py` 重新生成 `third_party/ybase/src/syntax/lang_table.c`，并按 `tests/unit/data/syntax/README.md` 重新生成差分测试的期望结果。
