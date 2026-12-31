# 共享库：ybase、YKit、YAgent

2026-12-20 定，12-21 做完（第 0–6 步，经过在计划里） · 计划：[第 18 批](../../plans/18-libs.md) · 调研和实测：`research/ycode-库拆分工程设计.html`

三个库都已经拆出来，ycode 以 submodule 引用（`third_party/ybase`、`ykit`、`yagent`），现在各有什么见 [`docs/structure.md`](../../structure.md)。之后[第 19 批](../../plans/19-desktop.md)又加了第四个共用的库 `libyremote`（远程桌面的引擎和控制页，从 YRemote 拆出），它不在这份设计里，只在下面的依赖图里补上了。下文写的“现在”都是 12-20 动手之前的样子。

ycode 和 YRemote（`../yremote`）用的是同一套底层和界面部件，以后的应用也一样。这份设计把能共用的代码拆成三个自有的库，供各个应用以 submodule 引入。它只回答“拆成什么样、为什么”；先后和完成标准在计划里。

## 已定的决定（LB0）

| 决定 | 说明 |
|---|---|
| 三个独立仓库 | `yaibest/ybase`、`yaibest/ykit`、`yaibest/yagent`；CUI、libnpf 照旧是 fork，不变。不做“合成一个仓库” |
| 前缀 | ybase：`yb_` / `YB_`；YKit：`kit_`；YAgent：`ya_`。ycode 自己的名字（core、ui、client、proto）继续用 `yc_` |
| 第三方 C 库 | 一律以源码目录 vendored 在应用里，不做 submodule。YRemote 现在的 libuv、yyjson、monocypher submodule 改成目录，和 ycode 同一版本 |
| 名字 | YKit：仓库 `cui-kit` 改名为 `ykit`，target `cuikit` 改为 `ykit`，头文件目录 `cuikit/` 改为 `ykit/` |
| 语言和许可证 | 三个库都是纯 C99、Apache-2.0，和 ycode 的规则一样；平台代码只在系统要求时用 Objective-C |

## 拆之前的状况（12-20 实测，当时的，不再更新）

- **两个应用钉的版本已经漂开**：CUI 是 ycode `e2fcd01`、YRemote `7d1767b`；libnpf 是 ycode `78de12c`、YRemote `bf7948f`，两边都从 fork 的 `ycode` 分支取。只有 cui-kit 一致（`77b8ce7`）。
- **YRemote 重复实现了底层**：`base/util`、`sha256`（内容和 ycode 的不同）、`os/{proc,fs,http,wake,clipboard,ipc,svc,time,font}`。
- **ycode 的下层已经干净**：`base/os/text/syntax/media/diagram` 由 `check-deps.sh` 约束，只往下依赖。规模：os 6.8k 行，base 1.5k 行，text 加 syntax 14.6k 行。
- **cui-kit 的公开头文件带着 ycode 的名字**：`look.h` 里有 `kit_palette`、`kit_pal()`、`kit_c()`，`icons.h` 里有 `kit_stroke`；ycode 里约 825 处在用。
- **模型直连已经能单独编译**：只用 `test_llm.c`、`sse.c`、`llm_*.c`，加上 base 的 util/url 和 `os/fs`，34 项检查全过。唯一的外部依赖是 `proto/msg.h`。
- **驱动和 core 绑死**：`drv_*.c` 都 include `core_internal.h`，各引用线程状态和消息 27–49 处，`yc_driver` 也定义在那里。
- **界面部件读 ycode 的数据**：`tabs.c` 引用 model / 资源 / 命令 97 处，`composer.c` 70 处，`threadlist.c` 58 处，`chat.c` 53 处。编辑器 14 个文件里只有 `editor.c`、`edmenu.c`、`park.c` 碰这些。

## 依赖关系（LB1）

```
应用（叶子，平铺钉住所有依赖）:  ycode   yremote   以后的应用
                                 │ │ │ │   │ │ │
     ┌───────────────────────────┘ │ │ └─┐ │ │ └──────┐
     ▼                             ▼ ▼   ▼ ▼ ▼        ▼
  ┌──────────┐               ┌──────────┐ ┌────────┐ ┌──────────────┐
  │   YKit   │  (互不依赖)    │  YAgent  │ │ libnpf │ │ 应用自己的 os │
  └─┬──────┬─┘               └────┬─────┘ └────────┘ │ （采集、音视频）│
    ▼      └──────────┐  ┌───────┘                   └──────────────┘
  ┌─────┐             ▼  ▼
  │ CUI │        ┌──────────────────────────────┐
  └─────┘        │ ybase（无界面，不链 CUI）      │
                 └──────────────┬───────────────┘
                                ▼
                 libuv yyjson sqlite zstd …（应用提供）

libyremote（远程桌面，12-22 起）在应用和上面这几个库之间：

  应用 ──► yremote_ui（控制页）───► YKit、CUI
                 │
                 ▼
  应用 ──► yremote_core（引擎）───► libnpf、ybase
                 │
                 ▼
           libuv yyjson monocypher（应用提供）
```

- YKit 依赖 CUI 和 ybase；YAgent 只依赖 ybase；两者互不依赖。
- libyremote 不依赖 YAgent，也没有别的库依赖它。ycode 只有 macOS 和 Windows 上的 `ycode` 链接它，`ycoded` 和 Linux 的构建不带；手机应用经 `yremote-kit`（2026-12-31，Swift、Kotlin 的画面和文件组件，只在手机上编）用它的引擎，和 `ycode_client` 合成一份库。
- 无界面进程（`ycode --core`、`ycoded`、YRemote 的 service 和 host）只链 ybase，需要时再加 YAgent，从不链 CUI。

## ybase（LB2）

| target | 内容（来自 ycode） | 依赖 |
|---|---|---|
| `ybase` | `src/base/` 全部 | libc |
| `yos` | `src/os/` 的通用能力：fs、proc、pty、http（三种实现）、wss、notify、trash、filemap、env、locale、autostart、daemon、wake、volumes、selfupdate、copy；`core/sched.c`（只依赖 base 和 os/proc） | ybase、libuv |
| `ytext` | `src/text/` | ybase |
| `ysyntax` | `src/syntax/`（含生成的 `lang_table.c` 和生成脚本） | ybase、ytext |
| `ymedia` | `src/media/` | ybase（Wuffs 由应用提供） |
| `ydiagram` | `src/diagram/` | ybase |

- 暂时留在 ycode：`menubar`、`perms_mac`（属于窗口或签名）、`machine.c`、`memzone`（确认通用后再搬）。
- YRemote 独有、但通用的（clipboard、ipc、svc、time）合进 `yos`；采集、编码、输入注入留在 YRemote。
- **反向引用要改成回调**：ybase 头文件里不能声明由应用实现的函数，例如 `proto/link.h` 和 `os/daemon.h` 引用的 `yc_core_serve`。应用通过注册回调把这些实现交给 ybase。
- Winc 翻译来的 syntax 带着它的出处：文件开头的说明、`NOTICE` 里 Winc 的条目、和 Winc `ad6d8bf` 的差分测试（零差异）、只能借鉴 `ad6d8bf` 及之前版本的规则，都跟着 `ysyntax` 走，并写进 ybase 的 CLAUDE.md。

## YKit（LB3）

| target | 内容 | 依赖 |
|---|---|---|
| `ykit` | 现在 cui-kit 的全部：控件、外观、动画、分栏和区块栈、托盘、图标、图表 | CUI、ybase |
| `ykit_workbench` | 树、列表、标签、dock、命令面板、窗格 | `ykit` |
| `ykit_editor` | 代码编辑器的部件：编辑、查找、折叠、补全的显示、Markdown 预览 | `ykit`、ytext、ysyntax、ydiagram |
| `ykit_term` | 终端的 VT 状态和绘制 | `ykit`、libghostty-vt |
| `ykit_agentui` | 消息卡片、工具行、审批卡、提问卡、输入框 | `ykit` |

- **部件不认识应用的数据。** 每个部件定义自己的数据源，可以是回调，也可以是每帧传进来的显示数组。应用里留一层“绑定”，负责把自己的模型、资源和命令接上去。
- 编辑器的数据源是 `kit_doc_provider`：取文本、请求存盘、通知外部改动。读写盘、备份、停放仍归应用（ycode 的 R1）。
- 终端的数据源是字节流：写入、改尺寸、信用。字节从哪儿来（core 的 PTY、SSH、libnpf）归应用。
- `ykit_agentui` 的输入是它自己的显示结构（文字切片、状态枚举、计数），**不 include YAgent 的头文件**。把 agent 事件转成这些结构的适配层放在应用里。
- 公开名字一律用 `kit_`：清掉现在的 `yc_*` 和 `ui_*`（见 LB6）。
- 文字：YKit 带 Fluent 子集的运行时和生成器（`ykit/i18n.h`），以及它自己部件的多语言文字；应用的文字归应用，应用可以经 `kit_host` 覆盖 YKit 的词（2026-12-21 改，见 [ykit-gallery.md](ykit-gallery.md) KG8）。
- 不进 YKit 的：会话列表、chrome、设置页、提供商页、bot 页。这些是 ycode 的产品页面，不是部件。

## YAgent（LB4）

| 期 | 内容（来自 ycode） |
|---|---|
| 第一期 | `core/llm/`、`core/net/` 的 SSE 和 WebSocket 编解码、`acp.c`（JSON-RPC）、`jsonl.c`、`mcplib.c`（MCP 客户端）、`tooldetail.c`、`acp_meta.c`、`modelmeta.c`、`client/toolrow.c`（工具行的说法，纯数据） |
| 第二期 | 驱动接口 `ya_driver` / `ya_host`，以及四个驱动（`drv_claude`、`drv_codex`、`drv_acp`、`drv_pi`） |
| 第三期 | 自研 agent 的运行时：工具循环、工具注册、审批策略、上下文管理（[api-client.md](../agent/api-client.md) 的 AP11），从一开始就写在 YAgent 里。最小版的循环 12-21 做了；全部的设计 12-28 写完，见[自研 agent 库](../yagent/library.md)（第 31 批） |

- **不 include ycode 的 `proto/msg.h`。** YAgent 定义自己的事件结构和错误码，`yc_msg` 只在 ycode 的适配层里出现。
- **库里不放文字。** 给人看的文字由 YAgent 给出 id（枚举），由应用翻译；外部程序的原话照原样传。YAgent 附一份 en-US 的 `.ftl` 片段，由应用的 `gen-i18n.py` 合并。
- **驱动只通过 host 拿东西。** `ya_host` 由应用提供：事件出口、调度车道、登录 shell 的环境、MCP 服务的地址、日志。驱动不碰线程、条目、数据库。现在“驱动只通过 `yc_ev_*` 报告事件”这条边界照旧，只是改成 `ya_` 的名字。
- 驱动的解析照旧要宽松（未知类型忽略）、有 fuzz target；搬家时只搬代码，不改行为。
- 不进 YAgent 的：`state.c` 和 `store.c`（线程、条目、SQLite）、`mcp.c`（ycode 提供给 agent 的 MCP 服务，内容是 ycode 的会话）、用量数据库、bot 和渠道。

## 必须先断开的耦合（LB5）

| # | 耦合 | 改法 |
|---|---|---|
| D1 | `acp.c`、`mcplib.c`、`net.c`、`llm.c` include `proto/msg.h` | YAgent 用自己的事件结构、错误码和文字 id |
| D2 | `yc_driver` 和 `yc_ev_*` 在 `core_internal.h` 里，驱动直接读线程状态 | 拆成 `ya_driver` 和 `ya_host`；ycode 的 core 只实现 host |
| D3 | `net.c` 依赖 `core/sched.h` | sched 下沉到 `yos`，车道的划分由应用配置 |
| D4 | 部件读 `M.` / `ui_res_use` / `CMD_*` | 部件定义数据源（LB3），ycode 的 view 改成绑定层 |
| D5 | cui-kit 公开头文件里的 `yc_*` / `ui_*` | 改成 `kit_*`（LB6） |
| D6 | ybase 头文件声明了应用实现的函数（`yc_core_serve`） | 改成注册回调（LB2） |

## 改前缀（LB6）

**ybase 改成 `yb_`。** 实测：ybase 头文件里有 896 个 `yc_` / `YC_` 名字（小写 473、宏 423），整个仓库约 1.9 万处使用；ycode 自己另有约 2 万处 `yc_`，不改。`yb_` / `YB_` 在 ycode、third_party 和 YRemote 里都没人用。

- **不能**整体把 `yc_` 换成 `yb_`：那会把 `yc_msg`、`yc_driver` 和 core 的函数一起改掉。要按 ybase 的符号表逐个替换（带词边界）。符号表从 ybase 的 `.h` 和 `.c` 一起收集：syntax 有 720 个名字只出现在 `.c` 里。
- 先做 D6，把应用实现的函数从符号表里排除。
- 在 core 和 ui 头文件里另有前向声明的 27 个名字（`yb_http_header`、`yb_language`、`yb_problem`、`yb_pty` 等），随符号表一起改。
- 生成的文件（约 413 处）不手改：改生成脚本（`gen-i18n.py`、`gen-brand-icons.py` 等），然后重新生成。
- 宏拼接（`themes_builtin.c` 的 `YC_TOK_##k`）正则看不到，按编译报错手改。
- `docs/` 里的名字（267 处）一起替换。没有名字存进数据库或协议，所以不影响兼容。
- 和搬目录放在同一步，一个提交做完，写进 `.git-blame-ignore-revs`，不留过渡头文件。挑没有别的会话在改的时间点做（近一周 222 个提交、改过 224 个 src 文件，冲突是主要风险）。

**YKit 改成 `kit_`**（约 825 处，机械替换）：纯重构，用 `tools/shot-diff.sh` 验证截图逐字节一致。

**YAgent 用 `ya_`**：从 ycode 搬过去的那一刻改名，反正 include 也要改。

## submodule 的规矩（LB7）

- **库里不嵌套依赖的 submodule。** YKit 里不放 CUI，YAgent 里不放 ybase。依赖由应用平铺放在 `third_party/` 下；库的 CMake 用 `if(NOT TARGET …) message(FATAL_ERROR …)` 检查（cui-kit 现在就是这么做的）。这样不会出现同一个库两份拷贝，也不会出现库钉的版本和应用钉的版本不一样。
- **库自己的 CI 和单独开发**：仓库里放一个 `deps.lock`（依赖的名字、URL、tag、提交），由 `tools/fetch-deps.sh` 拉到 `build/deps/`，这个目录不进版本管理。
- **版本**：每个库在头文件里导出 `X_VERSION_MAJOR/MINOR/PATCH`，接口的变化写进 `CHANGELOG.md`。版本从 0.x 起步，0.x 期间 minor 版本升级允许不兼容，但必须写进变更记录。库的 CMake 检查依赖的最低版本，不满足在配置阶段报错。
- **钉版本**：应用平时可以钉在开发中的提交上，发版前必须钉在 tag 上：annotated tag `vX.Y.Z`，等于库头文件里的版本，库的 origin 上也有。两个应用的 `tools/release.sh` 都先跑 `tools/check-lib-tags.sh`，不满足就停（`docs/releasing.md`）。
- **分支**：fork 上的 `ycode` 分支改名为 `yaibest`，YRemote 也用它。新的三个库用 `main`。
- **工具**（`tools/sub.sh`）：
  - `status`：每个 submodule 的分支、有没有改动、有没有没推的提交、和另一个应用钉的版本是否一致；
  - `push`：按依赖顺序（ybase → CUI → YKit → YAgent）推送，再提示提交指针；
  - `bump X`：把 X 升到远端最新，并列出这期间的 CHANGELOG；
  - `sync`：让两个应用钉同一组版本，或者列出差异。
- **CI 和 pre-push hook**：检查每个 submodule 指针都能在远端找到。
- **本地覆盖**：`-DYKIT_DEV_SRC=…` 这类 CMake 选项可以指向本地的工作副本，免去每改一点都要提交、升指针。CI 和发版不允许用。
- 改库的流程照现在改 CUI 的做：在 submodule 里提交、推送，再在应用里提交新的指针，应用的提交说明写明库里改了什么。

## 每个库都要带的（LB8）

- **CLAUDE.md**：语言、许可证、可以依赖什么、前缀，以及从 ycode 继承的约束：一切有上限、不阻塞、热路径不 malloc、截断不切在字符中间（`yb_snprintf`、`yb_utf8_cut`）、借来的指针不跨过会释放它的地方、外部输入有长度上限。
- **check-deps.sh**：检查分层和 include 越界，禁止直接用 `snprintf`。
- **测试**：对应的单元测试跟着代码搬过去（test_llm、test_acp_meta、test_tooldetail、test_mcplib 跟 YAgent 走，text 和 syntax 的测试跟 ybase 走）；fuzz target 和语料（`tests/fuzz/corpus/<target>/`）一起搬。YKit 没有可以搬的测试，改用 gallery（页面同时给截图比对和交互 fuzz 用，见 [ykit-gallery.md](ykit-gallery.md)）。
- **CI**：macOS、Windows、Linux 都跑，开 ASan/UBSan；ybase 和 YAgent 还要跑 iOS、Android 的交叉编译（手机端的 `src/client/` 依赖它们）。
- **许可证**：每个库有自己的 `LICENSE` 和 `NOTICE`；ycode 的 `gen-third-party-licenses.py` 改成遍历 submodule 汇总。
- **基准**：编辑器、终端、对话页的基准留在应用里（要测真实的数据通路），库里只放微基准。

## 不拆的

- ycode 的资源层（`core/res.c`、`client/res.c`）、`state.c`、`store.c`、core 进程和重连。这是 ycode 的架构；等第二个应用真要用“core 进程 + 资源订阅”时再单独讨论。
- `mcp.c`、用量统计、bot：都和 ycode 的数据绑在一起。
- YRemote 的采集、编码、输入注入。
