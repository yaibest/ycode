# ycode

用 CUI 做的原生 agent 桌面应用：一个 t3code 式的 coding agent 控制台。它以子进程方式驱动本机已安装的 agent CLI（Claude Code、Codex、OpenCode、Cursor 等），提供会话、diff、文件预览、终端、git worktree 和 checkpoint。

## 这份文件

这里只放规则、方向和基础信息：每次改动都要遵守、或者决定往哪走的东西。**功能怎么实现的、实测数字、踩过的坑写在 `docs/`**（末尾有索引，按要改的领域去读）。做完一个功能：实现说明写进 `docs/` 对应的文件；只有规则、方向、选型或分层变了才改这份文件。

## 方向与边界

- **只驱动用户本机已安装、用户自己登录过、未经修改的 agent CLI。** 应用不安装也不捆绑 Node；依赖 Node 的 agent 只在检测到本机有 Node 和对应 CLI 时启用。订阅登录只由 CLI 自己做，ycode 不碰 OAuth 凭据。
- **第三方 API 的 key 由 ycode 保存**（数据目录的 `agents.json`，0600），启动 agent 时经环境变量交给它；不进命令行参数、数据库、日志和发给窗口的消息。
- 多账号、多供应商是“档案”（照 t3code 的 ProviderInstance），不做协议代理。
- **文本任务可以直连模型 API**（2026-12-12，`docs/design/agent/api-client.md`）：翻译、写提交信息这类一问一答的活，可以不起 CLI，直接请求档案或“仅直连”端点的 OpenAI Chat Completions / Anthropic Messages（只用 key，不借用 CLI 的订阅登录）；会话仍只由 CLI 驱动，“仅直连”的端点不是 agent。
- **角色和 bot 是两样东西**（2026-12-23，第 21 批）：**角色**是“一次活由谁干、怎么干”（人设、agent、模型、权限、技能和 MCP），没有文件夹和记忆，派活、`@`、执行者菜单里用；**bot** 是常驻的助手，有自己的文件夹、记忆、自动化、对话和渠道，主人和它说话，它替主人盯事、派活、汇报。界面上不把一个叫成另一个，也不说“家”“启用 bot”。
- **bot 默认完全访问**：用每个 agent 自己最宽的模式，主人的话（包括他从渠道私聊来的）都这样；别人的话（群、渠道成员）和指明低权限的自动化低一档。合并或推送到主分支、发布、以主人的名义对外发消息、删工作树以外的东西，规则是先问主人：这是写给 agent 的规则，不是锁，界面上如实这样写。
- **派活由项目的主会话排**（2026-12-25 用户定，第 30 批，做到哪一步见 `docs/plans/30-lead.md`；设计 `docs/design/lead/lead.md`；12-29 真的用过以后改的在 `outcomes.md`，不一致时以它为准）：为的是用户只和一个会话协调，不是同时跑很多个。一个项目一份清单，存在 core；清单上一项是一个成果，由一个会话负责到底；主会话不写代码、不跑测试；开工、检查、合并、计时、上限由程序推进；排先后和验收只归主会话，bot 只看、加、转达。合到本地主分支是每份清单一个开关，默认关；推送、发布一直先问用户，全自动也一样。
- **自研 agent**（2026-12-28 用户定，第 31 批，第 0 步（三个小问题）做完并在 master 上，第 1 步起还没开工，做到哪一步见 `docs/plans/31-yagent.md`；设计 `docs/design/yagent/library.md`）：在 YAgent 里做一个自己的 agent：直接问模型（三大协议）、跑工具、审批、会话文件；扩展只走进程外（MCP、钩子命令、技能），钩子没答清楚一律当拒绝；第一版没有沙箱，默认先问。接进 ycode 当第五个 agent 是**最后一步**，那之前会话仍只由 CLI 驱动。
- **能力如实声明**：权限模式只暴露 agent 原生支持的；按用户设置自动应答审批可以，但不把它展示成一种“原生模式”。
- **添加项目时确认工作区信任**；来自仓库的命令（运行配置）第一次运行前和改动后都要确认。
- 界面上不使用 “Claude Code” 作为本产品的名字；不出现 Winc 的名字、图标和主题名。
- **名字的写法**（2026-12-10）：给人看的名字是 **YCode**（窗口标题、菜单栏、`YCode.app`、安装包和快捷方式的显示名、界面文字、网站正文；网站的字标是等宽全大写 YCODE）；标识一律小写 **ycode**（可执行文件、命令、数据目录 `~/.ycode`、bundle id `dev.ycode.app`（手机应用是 `best.yai.ycode`，2026-12-18 定）、MCP 服务名、分支前缀 `ycode/`、仓库、下载文件名、协议里的 `name`）。
- **术语沿用 t3code 的 glossary**：Environment / Project / Thread / Turn / Session / Checkpoint / Runtime mode / Interaction mode。界面中文里 Thread 叫“会话”，代码里叫 thread。
- 参考与借鉴：`sources/t3code` 只参考设计，不复用代码，不对接它的私有 RPC；设计编排、provider、checkpoint 之前先读 `sources/t3code/docs/internals/` 里对应的文档。`sources/Winc` 可以借鉴，也可以翻译成 C，每处都要致谢：翻译的文件开头写 `/* Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/<路径>, Apache-2.0. */`，只借常量或片段的在旁边注明，并更新根目录的 `NOTICE`。
- **Winc 只能借鉴 `ad6d8bf`（2026-11-24，Apache-2.0）及之前的版本。** 上游从 `be2eb96c`（2026-11-28）起改成 GPL-3.0-or-later，之后的代码不看、不抄、不翻译，否则 ycode 要跟着变成 GPL。`sources/Winc` 钉在标签 `ycode-apache-base`（= `ad6d8bf`），不要 pull 或切到更新的提交；差分测试说的“Winc 原版”也是这个提交。
- 参考过的其他产品（t3code、Orca、Cindy 等）只在 `README.md` 的致谢里列一次；`docs/` 里直接写我们的设计和理由，不写“某某的做法”“对照某某”。Winc 的出处说明（`NOTICE`、文件开头）是许可证要求，照旧保留。
- 阶段：照 Winc 逐像素复刻的阶段已结束，界面改动不再要求和 Winc 一致，也不再跑像素比对。远程模式做完了（第 9 批，打洞是第 16 批，远程桌面是第 19 批；实现和没做的见 `docs/remote.md`，设计 `docs/design/remote/`）：SSH、直连、经平台（能打洞就直连，否则中转），直连和中转用 libnpf；平台服务端用 Go，在单独的仓库，这里的语言规则只管本仓库。新代码仍要“远程就绪”（见约束里的 R1–R8）。Windows 在 102windev 上跑过全量自测（最近一次 2026-12-11：350 通过 / 0 失败 / 13 跳过，见 `docs/testing.md`），Linux 只跑过一个自测场景；不上 Mac App Store（不能开 App Sandbox）。手机端（2026-12-17 定，`docs/design/mobile/`，计划第 17 批）：只做客户端，连电脑上的 core；iOS、Android 两个原生应用，放在 `apps/`；核心是会话和项目；2026-12-31 起也能看、控制电脑桌面和互传文件（`docs/mobile.md` 的“远程桌面和文件”）。

## 语言与依赖

- **ycode 用 Apache-2.0**（2026-12-08 定；根目录 `LICENSE`）。引进的代码和依赖必须能并进 Apache-2.0：宽松许可证可以，GPL/LGPL/AGPL/MPL 和来源不明的代码不行。
- **我们自己写的代码全部用纯 C（C99，与 CUI 一致）**，core 和 UI 都是。平台层只在系统要求时用 Objective-C（`.m`），做法同 CUI。不使用 Rust、Go、C++，也不捆绑 Node。如果某部分看起来非用别的语言不可，先停下来问用户。
- **唯一的语言例外：手机应用**（2026-12-17 用户定）。`apps/ios/` 用 Swift（SwiftUI），`apps/android/` 用 Kotlin（Jetpack Compose），只写界面和系统接口（相机、Keychain / Keystore、推送、深链接）；连接、协议、解析外部输入、版本和缓存一律放在 `src/client/` 的 C 里（Android 经一个薄的 JNI `.c`）。手机应用的依赖同样只用能并进 Apache-2.0 的许可证，接入前打开它的 LICENSE 核实；用 Swift Package Manager / Gradle 钉死版本和校验和，优先用成熟的库和系统自带的能力。
- 第三方依赖只用宽松许可证（MIT、BSD、zlib、Apache-2.0、公有领域）的 C 库，以源码形式 vendored（CUI、libnpf 是 submodule，见下面“目录与分层”），用 CMake 构建。依赖可以按它自己要求的 C 标准编译：libuv 需要 C11，就把它设成独立的 C11 目标；我们的代码保持 C99。加或换依赖后用 `tools/gen-third-party-licenses.py` 更新 `THIRD-PARTY-LICENSES.txt`（每个安装包都带它）。
- **唯一例外是 libghostty-vt。** 这个库用 Zig 写成，但对外是稳定的 C ABI。在 CI 里用固定版本的 Zig 为每个平台编译成静态库，然后 vendored 头文件和 `.a`/`.lib`。我们只通过 C 头文件调用它；日常开发和应用构建都不需要 Zig，也不写 Zig 代码。
- 选型（理由、版本和细节见 `docs/structure.md`）：

| 用途 | 选择 |
|---|---|
| 事件循环、管道、定时器、子进程 | libuv。Windows 最低 10，macOS 11+，Linux glibc 2.28+ |
| PTY | 自己写：POSIX `forkpty`，Windows ConPTY |
| JSON | yyjson |
| 持久化 | SQLite amalgamation，WAL，数据库只放本地用户目录；数据目录一律是 `~/.ycode`（2026-12-03 起，三个平台一样；`YCODE_DATA_DIR` 可以改） |
| 语法高亮 | ybase 的 `src/syntax/`：Winc 的 winc-syntax 翻译成的 C，和 Winc 原版（`ad6d8bf`）做差分测试，必须零差异。不用 tree-sitter |
| 终端 VT 解析 | libghostty-vt（必须 `-Dsimd=false`，否则引入 C++） |
| 图片解码 | `libghostty-vt.a` 里的 Wuffs，三个平台同一套；不用系统解码器 |
| 压缩 | zstd（BSD；读 Codex 的 `.jsonl.zst`；远程连接的帧压缩，2026-12-14 起编进压缩部分） |
| 解压 .xz | XZ Embedded 的解码器（0BSD；SSH 主机的构建以 xz -9e 发布，2026-12-17） |
| 更新的签名校验 | Monocypher（BSD-2-Clause / CC0，Ed25519 和 BLAKE2b；验 minisign 签的更新清单） |
| 二维码 | qrcodegen（Nayuki，MIT；分享码的二维码） |
| HTTP（出站） | 只有 core 发（ybase 的 `os/net`，2026-12-11）：macOS NSURLSession、Windows WinHTTP、Linux 的 `curl` 子进程；系统的代理和证书，不自带 TLS。WebSocket 同前两者，Linux 推后（`docs/design/os/network.md`） |
| Git | 以子进程调用 `git` 和 `gh` |
| SSH | 以子进程调用系统的 `ssh`（2026-12-23，`docs/servers.md`）；SFTP 的编解码自己写，不引入 SSH 库。密码只在 core 的内存里 |
| 界面文字 | YKit 的 Fluent 子集（`ykit/i18n.h`，2026-12-22 起；语言归程序：ycode 的语言和文案在 `src/ui/lang/`，YKit 只带它自己部件和 CUI 的词） |

- 纯 C 的内存安全靠这几样兜住：按生命周期分配的 arena；“指针 + 长度”的切片；开 ASan/UBSan 的调试构建；**所有解析外部输入的代码都有 fuzz target**（`tests/fuzz/`，ybase 的在它自己的 `tests/fuzz/`）。

## 目录与分层

`src/` 按层分目录，**每层只能 include 它下面的层**；`tools/check-deps.sh` 检查，`tests/run.sh` 也会跑它。基础、纯库、平台三层是 **ybase**（`third_party/ybase`，submodule `yaibest/ybase` 的 `main`，2026-12-20 第 18 批拆出；名字 `yb_` / `YB_`，include 照旧写 `"base/…"`、`"os/…"`；它有自己的 `CLAUDE.md`、测试、fuzz 和 `tools/check.sh`），ycode 自己的是契约、服务端、客户端核心、客户端四层。agent 核心的一部分是 **YAgent**（`third_party/yagent`，submodule `yaibest/yagent` 的 `main`，2026-12-20 第 18 批第 3 步；名字 `ya_`，include 写 `"llm/…"`、`"rpc/…"`、`"mcp/…"`、`"tool/…"`、`"model/…"`、`"present/…"`）：模型 API、JSON-RPC 传输、MCP 库、工具调用的细节、模型元数据和工具行，服务端可以 include，客户端核心和客户端只能 include `present/`；它只依赖 ybase。ybase 里不写任何程序的名字，ycode 的名字在 `proto/app.c` 的 `YB_APP`。每层的内容见 `docs/structure.md`，各文件的分工见 `src/core/core_internal.h` 和 `src/ui/ui_internal.h` 开头的表。

| 层 | 目录 | 可以依赖 |
|---|---|---|
| 基础（ybase） | `third_party/ybase/src/base/` | 只有 libc |
| 纯库（ybase） | ybase 的 `src/text/`、`src/syntax/`、`src/diagram/`、`src/media/` | base（syntax 还可以用 text）。不碰线程，不读文件 |
| 契约 | `src/proto/`：core 和 UI 之间的全部约定 | base |
| 平台（ybase） | ybase 的 `src/os/`：所有因平台而异的代码，文件按“能力_平台”命名 | base |
| 服务端 | `src/core/` | base、proto、text、syntax、media、os；**不碰 ui，也不碰 CUI** |
| 客户端核心 | `src/client/`：连接、资源订阅、客户端读模型，桌面窗口和手机应用共用（第 17 批建） | base、proto、text、syntax、os；**不碰 core、ui、CUI** |
| 客户端 | `src/ui/` | base、proto、text、syntax、media、diagram、os、client、CUI；**不碰 core** |

- 新文件放进它所属的层和子目录，同时更新这一层的文件表（`core_internal.h` 或 `ui_internal.h`）和 `CMakeLists.txt` 里这一层的列表（`YC_*`）。两边都要用的代码往下沉到 base、text 或 proto。
- 一个子目录只放一个领域的代码。一个文件超过 2000 行左右时按职责拆开。
- 生成的文件不手改，改源头后重新生成：ybase 的 `syntax/lang_table.c`（它的 `tools/winc-syntax-langs.py`）、`ui/look/filekinds_table.c`、`ui/look/brandicons_table.c`、`ui/lang/tr_table.c`、`ui/lang/tr_ids.h`、`THIRD-PARTY-LICENSES.txt`（生成脚本见 `docs/structure.md`）。
- `third_party/cui`、`third_party/libnpf`、`third_party/ykit`、`third_party/ybase`、`third_party/yagent`：**git submodule**，指向 yaibest 的仓库（fork `yaibest/CUI`、`yaibest/libnpf` 的 `yaibest` 分支（2026-12-20 前叫 `ycode`，旧名已被规则禁止推送），`yaibest/ykit`、`yaibest/ybase`、`yaibest/yagent` 的 `main`；2026-12-19 起，YRemote 也用它们）。改它们：在 submodule 里改、提交、推到 fork 的 `yaibest` 分支（推送的时机见“做完”），再在 ycode 里提交新的 submodule 指针（两边各一个提交，ycode 的提交说明写明 submodule 里改了什么）。同样是 submodule 的还有 `third_party/libyremote`（远程桌面的引擎和控制页）和 `third_party/yremote-kit`（2026-12-31：手机上的远程画面和文件，iOS、Android 的组件；公开仓库，规矩在它自己的 `CLAUDE.md`），都是 YRemote 拆出来的，`main` 分支。`tools/sub.sh` 看每个 submodule 的状态、检查指针都已推送（pre-push 会跑）、按依赖顺序推送、和 YRemote 对齐版本（第 18 批，`docs/design/libs/libs.md` LB7）。CUI：**修改前先读并遵守 `third_party/cui/CLAUDE.md`**，每加一项改动同步更新 `third_party/cui/README.ycode.md`；libnpf：每项改动一个提交，记进它的 `README.ycode.md`，钉在平台支持的版本上。克隆后 `git submodule update --init`。
- `research/`（不进版本管理，只在本地）：设计和调研报告，本地 HTML。整理后的设计在 `docs/design/`，分批的计划在 `docs/plans/`，两者和报告不一致时以 `docs/design/` 为准。动到对应领域前先读：总体设计 `ycode-ade-设计.html`；异步资源、调度、流控、远程就绪 `ycode-异步资源设计.html`；core 拆成独立进程 `ycode-core拆分设计.html`；界面形态（A、C 布局）`ycode-界面形态.html`；root 和会话草稿 `ycode-root与会话草稿设计.html`；对话页和 agent 能力 `ycode-对话页优化设计.html`；多账号多供应商 `ycode-多账号与多供应商设计.html`；竞品差距和补齐顺序 `ycode-竞品差距与借鉴.html`；问题清单 `ycode-问题清单与方案.html`；远程（SSH、libnpf、平台）`ycode-远程设计.html`。
- 根目录只放构建入口和文档。构建输出在 `build*/`，本地草稿在 `tmp/`，两者都不进版本管理。

## 架构不变量

细节（表结构、资源键、消息、进程和重连）在 `docs/core.md`，agent 相关的在 `docs/agents*.md` 和 `docs/subagents.md`。

- **core 拥有状态，UI 只有副本。** 项目、线程、条目、checkpoint、信任、agent 目录、环境归 core；窗口布局、标签、终端模拟器归客户端。UI 不推导、不修改核心状态；列表要的汇总（“等你”、计数）由 core 算好放进摘要（`EV_SUMMARY`）。
- **唯一例外：编辑中的文档文本归 UI 线程**（按键到出帧 4 ms）。读写盘、监视、格式化、外部改动检测仍归 core。
- **core 是独立进程**（`ycode --core`），和 UI 之间**只传 `yc_msg`**（`src/proto/msg.h` 的 EV_*/CMD_*）。消息必须能经 `proto/wire.c` 编解码（不放指针，二进制带长度）；新加的 EV 要在 `proto/route.c` 登记受众。
- **UI 要显示的数据是资源**：视图每帧 `ui_res_use(键, 优先级)`，core 按键计算、带版本推送。新的显示数据都做成资源，不再加“请求 + 回复事件 + loading 标志”。修改类操作仍是 CMD。一直显示的指示不依赖某个视图打开时才订阅的资源。
- **条目按需在内存里**：启动只读 projects 和 threads，条目分页取，空闲的线程从内存释放。数据库 schema 按 `PRAGMA user_version` 逐步迁移，每步全部或全不。
- **线程规则**：`cui_ctx` 只在 UI 线程用，worker 从不调 CUI。core 的耗时工作一律经 `core/sched.c` 的车道进线程池（不直接调 `uv_queue_work`）；工作函数只产出数据，改核心状态在 loop 上的 after 回调里。
- **agent 接入通过驱动接口**（YAgent 的 `ya_driver`，2026-12-21 第 18 批第 5 步起四个驱动都在 YAgent 的 `src/drv/`）：驱动只通过宿主（`ya_host`，ycode 的实现在 `core/agent/yahost.c`）报告事件、拿东西，不直接操作线程、item 和数据库；配置项统一成 ACP 的 `configOptions` 形状，只报告这次会话真的有的。四个驱动：`drv/claude.c`（协议没有公开规范，解析要宽松，未知类型忽略）、`drv/codex.c`（字段名以已安装 codex 生成的 schema 为准）、`drv/acp.c`、`drv/pi.c`（`pi --mode rpc`，2026-12-11）。
- **core 不发英文**：给人看的文字用 `YC_T("core-…")` / `yc_t`，由 UI 换成当前语言；外部程序的原话照原样传。
- **文件夹的东西按 root 定位，会话的东西按线程。** 新会话先是 UI 里的草稿，发出第一条消息时 core 才建线程。
- **Checkpoint**：每个 turn 前后各拍一次快照，放在隐藏 ref，用临时 index 构建，不动用户的分支和暂存区。revert 只在驱动能回退对话时提供。
- **启动环境**：GUI 启动拿不到 shell 的 PATH，core 捕获一次登录 shell 的环境；要启动程序的命令在它就绪前排队，其余照常立即处理。

## 性能、资源与健壮性约束

所有改动都要满足下面这些约束，评审时逐条对照。依据和实测数字见 `research/ycode-异步资源设计.html`（第 1 节是实测，第 18 节讲远程）。现有代码里还有不满足的地方，按那份设计的第 15 节逐步改掉；新写的代码必须满足。

**规模：随视图增长，不随数据增长**
- 内存、启动时间、每帧耗时只能和屏幕上看得见的东西成正比，不能和历史条数、仓库里的文件数、文件大小成正比。启动时不加载、也不推送全部数据；历史、目录、diff、搜索结果一律按需取、分页或分批。
- 每帧不做和总量成正比的重活：分配、解析、测量、着色、diff 只对可见部分做，结果按（键，版本）缓存。滚动区一律虚拟化。列表要显示的汇总（计数、“等你”）由 core 预先算好放进摘要，不在构建时扫描。
- UI 线程上处理一个事件或一次按键，计算不超过 1 ms；更重的放到线程池或 UI 自己的工作线程，结果带上版本再回来。预算：按键到出帧 4 ms，滚动 2 ms，每帧 drain 4 ms。
- 热路径（每帧、每个 token、每一行）不 malloc：用栈缓冲、复用的缓冲，或按生命周期分配的 arena。

**可视区域与尺寸：滚动、列表、菜单、弹层、对话框**（2026-11-29 用户要求，评审时逐条对照）
- 任何浮层和容器都不超出窗口：菜单、下拉、弹层有最大高度（CUI 的弹层不高于 `max_height` 和锚点那一侧的空间；菜单自己会滚动，别的弹层里的长列表要放进填满剩余空间的滚动区），对话框用 `kit_dialog`（内容在滚动区里，不高于窗口剩下的空间）；放不下的内容在它自己里面滚动，绝不能被裁掉又滚不到。按钮、搜索框这类操作（对话框底部、列表顶部的搜索）固定在滚动区外面，总看得见。
- 尺寸跟内容走，有上下限：内容少时收紧（不留大片空白），多时长到上限再滚动。滚动区的高度取“上一帧量出的内容高度（`cui_scroll_get` 的 `content_h`）”和“剩下的空间”里较小的那个，不写死一个总是很高或总是很矮的值。
- 长列表虚拟化：只构建视口里的行（加上下几行余量），其余用占位块撑出高度；行高固定或能估算。会到几百条的数据（模型列表、会话、文件、搜索结果）一律这样，不一次构建全部。
- 宽度：路径、URL、id 这类不能换行的长文字要缩写（`~`、中间省略）或截断后悬停看全文，不能把行撑出容器；容器在窄窗口里改单列或换行，不横向溢出。
- 改到这类界面时，在小窗口里截图看（`YCODE_WINDOW=1100x600`、`900x700`），并且要有足够多的数据（几十上百条），不能只看数据少、窗口大的情况。

**一切都有上限**
- 每个队列、缓存、缓冲、列表都有条数或字节上限，定义成常量，旁边写明到上限时怎么办：丢掉最旧的、截断并标明、背压，还是报错。没有上限的增长按 bug 处理。
- 读外部输入（子进程输出、文件、agent 消息、终端字节）一律带长度上限，超出时有明确的行为，不能 OOM。
- 生产者比消费者快时用背压，不用无界缓冲：终端按信用读 PTY；流式文本每轮 loop 合并成一条消息；只在队列从空变为非空时唤醒 UI。
- 缓存有字节预算和淘汰策略（LRU），大小在指标里看得到。

**不阻塞、能取消、有截止时间**
- core 的 loop 上不读写文件、不等子进程、不跑耗时的 SQL（小的 SQLite 写入除外）；UI 线程不做磁盘 I/O（映射字体文件除外：启动时一次，之后遇到新文字时按需映射；图片预览已改由 core 的 `RK_IMAGE` 读取和解码）。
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
- 一份数据只存一份：跨线程时交出所有权，不复制；UI 不把 core 发来的数据在 read model 里再复制一份；文件内容交给编辑器后，缓存里只留元数据。跨进程的例外：core 按键留最后一次的结果（`core/res.c`，有字节预算，回到视图时不用重算），UI 侧照样有自己的副本。
- 按生命周期分配：一个资源版本一块 blob，一次释放；帧内的临时数据用帧 arena。
- 字符串用“指针 + 长度”的切片，热路径里不 strlen、不 strdup。
- 大文件 mmap 或分块读，不整个读进内存。
- 小分配失败视为致命错误，统一检查后 abort；大分配（文件、图片、diff）失败时要降级并给出提示。
- 固定开销（GPU 驱动、整屏缓冲）不压；随数据增长的部分必须压。
- **借来的指针不跨过会释放它的地方**（2026-12-03 状态栏读到已释放的问题列表闪退）：指向资源数据（`r->data`）或别的对象拥有的数组（编辑器的 `probs`、`syms` 这类）的指针，只在取到它的那段代码里用，不存进结构体或 `static` 留到之后：中间的一次收结果、drain、关闭、换文档都可能释放它。要留就存拷贝，或者存（id，版本）到用时再取。用地址判断“还是不是同一个”也要带上不会复用的 id，因为释放的地址会被下一次分配用上。

**健壮性**
- 解析外部输入的代码要扛得住截断、超长、非 UTF-8、内嵌 NUL 和恶意内容，而且必须有 fuzz target。二进制数据带长度传递，不当 C 字符串处理。
- **文字按字节截断时不能切在字符中间**（2026-12-07 标题截到 60 字节显示成 U+FFFD）：格式化进定长缓冲一律用 `yb_snprintf`（会去掉输出末尾不完整的字符；`tools/check-deps.sh` 禁止直接用 `snprintf`）；截断后面还要接别的内容时（`%.*s` 后面还有字、`yb_strndup`、`memcpy`），长度用 `yb_utf8_cut` / `yb_utf8_ceil` 算（`base/util.h`）。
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

## 界面规则

- **视图只用 kit**（YKit：`third_party/ykit`，submodule `yaibest/ykit`，2026-12-19 从 ycode 拆出；接口和例外清单在 `ykit/kit.h`，配色、图标、动画时钟、尺寸在 `ykit/look.h`、`metrics.h`；ycode 交给它的文字、标志、语法配色在 `look/kithost.c`。改它照 CUI 的流程：在 submodule 里提交、推送，再提交 ycode 的指针；YKit 有自己的 `CLAUDE.md`，推送前跑它的 `tools/check.sh`；YKit 内部的纯重构要它自己的 `tools/shot-diff.sh`（gallery 的截图）逐字节一致，改到 ycode 的绑定层再加 ycode 的 `tools/shot-diff.sh`）；直接用 CUI 的只有布局、canvas、markdown、输入区、代码编辑器、selectable。`tests/run.sh` 会检查。条目的颜色用 `kit_item_color`，行的底色用 `kit_row_band` / `kit_item_band`，不自己挑颜色。
- **界面上不写英文字面量**：文案在 `src/ui/lang/locales/<语言>/*.ftl`（en-US 是源语言），代码里用 `TR` / `TRF` / `TRS`；改了 `.ftl` 就用 `tools/gen-i18n.py` 重新生成。
- **数据没到时不出空白帧，也不用转圈或 “Loading…”**：有旧内容就先保留 150 ms，超过才出骨架（`kit_skeleton`）；原来就是空的从第一帧出骨架；内容到了淡入。新的“第一眼看得到、要等数据”的地方都这样做。
- 对话框用 `kit_dialog`，大小从五种里选（`.size`，不写 `.width`）；浮层、列表、宽度的要求见上面的“可视区域与尺寸”。
- **浮着的东西和卡片一套样子**（2026-12-30，`docs/design/ui/surfaces.md`）：颜色、圆角、留白、影都在 YKit，视图里不写数字；卡片用 `kit_card_box`（嵌在页面里的，或 `.floating`），凹下去的一块用 `kit_well`，表单的一项用 `kit_form`，说明文字用 `MUTED`。
- **“现在是哪个”的勾放在行尾**，前面不留空位；多选才用前面的勾选框；同一个东西在一个弹层里只打一个勾。
- **选项目一律用 `views/projpick.h`**，不自己拼列表。
- 弹窗、设置页、弹层里，看图标就懂的小操作用 `kit_icon_button`（悬停说明就是它的名字）；主要操作、确认危险操作、图标猜不出来的用文字。
- 删了找不回来的，先问一句：`kit_confirm`（按钮下面的小弹层）；要列内容、有选项、或从菜单里点的用 `kit_dialog`。
- **开合和切换一律有动画**（2026-12-03 用户要求）：面板、抽屉、侧栏的栏、折叠区的打开和关闭用 `kit_fold_progress`（160 ms，按完整尺寸排版、边长边露出）；最大化和还原用 `kit_ease_progress`（220 ms）；被挤走或被盖住的部分同时淡出（`kit_squeeze_opacity`）；标签和分段的切换，选中的块滑过去（`kit_segmented`），下面换掉的内容淡入。不允许瞬间出现或消失。细节和例子见 `docs/ui.md` 的“动画”。
- 带展开项的列表，子行比组标题缩进一级（`KIT_CHILD_INDENT`）。
- **布局的差别写进预设**（2026-12-09 第 14 批）：几何在 `src/ui/layout/presets.c` 的树里，行为在 `ui_layout` 的字段里；组件只问布局“做什么”（`ui_lay()->...`），不问“是哪个”（`tools/check-deps.sh` 查）。侧栏、面板、抽屉、终端这类开合、最大化、窄时盖住或浮起用 `ui/layout/` 的 `split`，区块用 `stack`，不再自己写。
- 快捷键的显示一律从 `keys.c` 的表取（`ui_keys`、`ui_tip`）。
- 新设置：`settings.h` 加 `PREF_*`、`settings.c` 的表和 `ROWS` 各加一行、`.ftl` 里加名字和说明，读值用 `ui_pref`。
- 自绘标题栏那一条里，每个栏的空白处都要用 `ui_drag_area` 标出来。同一帧可能同时出现的可交互部件要用不同的 id（或 `cui_push_id`）。
- 文字纵向位置用 `kit_text_top`，不用 `cy - height/2`。
- **token 数优先用单位显示**（2026-12-04 用户要求）：K / M / B（`105K`、`1.5M`），不写成 `104,528`；统一用 kit 的 `kit_count_text`（2026-12-05 从 `chat.c` 挪过去），不另写一份；用时同样用 `kit_duration_text`。
- 同一时刻每个入口只出现一次（标题栏、面板栏不放重复的按钮）。

## 构建与测试

命令、环境变量、已知失败、基准数字的全文在 `docs/testing.md`。

- 开发构建：`cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON && cmake --build build -j8`。
- **测什么、什么时候全量**：小任务只测改到的内容：`ycode_unit`（或其中相关的那几项）加上受影响的那一两个自测场景，单独跑（`env ... YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_<名字>=1 build/ycode`，数据目录照 `tests/run.sh` 的 `fresh` 带 mock agent）。**全量 `tests/run.sh` 只在一批较多的改动做完、或改动较大时跑**（core 的消息处理、协议、会话格式、`model.c` / `chrome.c` / 自测的步骤机制这类共用代码），全量约 10 分钟。汇报时写明跑了哪些、全量留到什么时候。
- 新功能给 `src/ui/test/selftest.c` 加一个场景并在 `tests/run.sh` 里登记；不需要 UI 的部分写进 `tests/unit/`。改到界面要看自测截图（`YCODE_SHOT_DIR`），浮层和列表还要在小窗口、多数据下看。
- **测试不碰用户的东西**：`YCODE_DATA_DIR`、`YCODE_TRASH_DIR` 指向临时目录；手动跑自测用带 mock agent 的数据目录，否则会用上真实 agent、消耗额度。
- 改到真实 agent 驱动时，直接用真实 agent 跑一次自测验证，不用先问（`YCODE_AGENT=claude-code` / `codex-cli` / `omp`；2026-12-04 用户要求）。**一律用成本最低的模型、最低的思考层级**（Claude 用 haiku，Codex 和 omp 用目录里最便宜的模型；思考层级取它列出的最低一档），在线程选项里指定（`CMD_NEW_THREAD` 的 s4，如 `{"model":"haiku","thought_level":"low"}`；ACP 用 agent 自己的选项 id，omp 是 `"thinking":"off"`；自测里用 `selftest.c` 的 `real_options`），不用默认模型。例外（2026-12-29 用户定）：试主会话的规则用他真用的模型（Opus），新旧两版对着比。
- 改到 core 或解析外部输入的代码后跑 `tools/fuzz.sh replay`（也跑 ybase 的；改了 ybase 先在 `third_party/ybase` 里跑它的 `tools/check.sh`）；改到解析外部输入的代码后再跑 `tools/fuzz.sh 60`，崩溃输入放进 `tests/fuzz/corpus/<target>/`。
- 改到热路径或数据通路后跑 `tests/bench.sh` 的相关项，超预算就是回归。
- 改到 Windows 或 Linux 代码后跑 `tools/check-cross.sh`（这里没有那两种机器，只做交叉语法检查）。
- 改 CUI 后在独立构建目录里跑它的 `ctest`；已知失败列在 `docs/testing.md`，不算新回归。

## 做完

2026-12-25 用户定的：

- **做完就提交**：和改动有关的测试过了，就提交到会话所在的分支，不等用户说“提交”。只 `git add` 自己改的文件，一件事一个提交。
- 测试没过、没跑成，或者拿不准是不是用户要的：先不提交，写明是哪一条。
- 推送、合并到主分支、发版，等用户说。
- 子模块的改动照样提交：先在子模块里，再提交 ycode 的指针；推送一起等用户说，先推子模块（`tools/sub.sh push`）。
- **结尾写三样**：改了什么，检查的结果，没试过的。看到别的该改的，列出来，由用户定。

## docs 索引

改到哪个领域，先读对应的文件；改完同步更新它。

| 文件 | 什么时候读 |
|---|---|
| `docs/structure.md` | 选型的理由和细节、每层有什么、生成文件和更新依赖的脚本 |
| `docs/core.md` | core 的状态和数据库 schema、core 进程和重连、消息路由、资源（`RK_*`）列表、调度车道、设置、checkpoint |
| `docs/agents.md` | 驱动接口和四个驱动、配置项和输入框的选择块、“/”命令和压缩、标题栏的状态和上下文用量、厂商标志 |
| `docs/agents-session.md` | 运行中的会话：排队和插话、停止、额度和限额后续跑、系统通知、空闲休眠、导入已有会话、同会话换 agent |
| `docs/agents-accounts.md` | agent 目录和 `agents.json`、档案（多账号、多供应商）、续接身份、供应商对话框、在窗口里登录 CLI |
| `docs/agents-mcp.md` | ycode 给 agent 的 MCP 服务（其他会话的工具） |
| `docs/subagents.md` | 子 agent 的行、卡片、子线程，后台任务 |
| `docs/bots.md` | bot：记录和文件夹、会话、权限、自动化、问主人、bot 页、记忆、搜以前的对话、它自己的技能、渠道、常驻和托盘、搬家、看一看、自测 |
| `docs/roles.md` | 角色：字段和 `roles.json`、派活（被驱动的会话、报告、名册、节流）、技能、跨项目派活 |
| `docs/chat-review.md` | diff 批注、AI 写提交信息、会话的置顶 / 归档 / 稍后、回退；输入框的历史、引用、暂存、大段粘贴、工具调用密度 |
| `docs/design/ui/surfaces.md` | 改菜单、弹窗、下拉、提示、卡片的样子，加弹窗，选项目 |
| `docs/ui.md` | 过渡和骨架、长对话的虚拟化、窗格、项目 / root / 草稿、A 和 C 布局、会话列表、审批卡片、工具行、命令面板、粘贴图片、设置窗口、kit、动画、清单的界面 |
| `docs/editor.md` | 编辑器、大文件、停放的文档和备份、书签、格式化、差异标签、Markdown 预览和 Mermaid、词法器的怪癖 |
| `docs/language-files.md` | 用户的语言文件（`syntaxes/*.json`）：写法、每个字段的效果、上限、排查；加字段时的步骤 |
| `docs/network.md` | 出站的 HTTP：`core/net` 的宿主和三种实现、放行规则、代理、上限、线程池的桥、测试 |
| `docs/remote.md` | 远程（第 9 批）：权限档、bridge 和 SSH link、窗口内切换环境、环境目录、ycoded、测试和进度 |
| `docs/servers.md` | 服务器（第 22 批，SSH）：登记、导入、连接和问答、给 agent 的工具、记录、终端和文件、测试 |
| `docs/search-git-terminal.md` | 侧栏搜索、Git 视图、分支卡片、终端面板、运行配置 |
| `docs/fonts.md` | 系统字体回退、可选的编辑器 / 终端字体、画不了的字体格式 |
| `docs/cui.md` | 已经加进 CUI 的接口和修复（用之前先查有没有） |
| `docs/platform.md` | 实现子进程、PTY、环境捕获、macOS 权限和签名时必读 |
| `docs/testing.md` | 自测和 core 的环境变量、fuzz、性能预算和实测数字、已知的测试失败 |
| `docs/packaging.md` | 图标、macOS / Windows / Linux 打包 |
| `docs/release-runbook.md` | **发版时照它一步步做**（定版本、写日志、跑脚本、看 CI、核对、撤回） |
| `docs/releasing.md` | 版本号、发版流程的机制、签名、应用内更新、数据库的新旧保护 |
| `docs/usage.md` | 用量统计（会话日志的索引、`usage.db`、口径、查询）和套餐额度 |
| `docs/mobile.md` | 手机端（第 17 批）的实现：验证的结果、`src/client/`、交叉构建、怎么测；设计在 `docs/design/mobile/mobile.md`（分层、`ycode_client.h`、版本错位、范围、第三方库） |
| `docs/known-issues.md` | 已知问题和剩余缺口 |
| `docs/site-media.md` | 官网的截图和视频：演示环境、导出会话、录制模式、镜头 |
