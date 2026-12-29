<div align="center">

<img src="packaging/icons/png/128.png" width="96" alt="ycode">

# YCode

**你本机所有的 coding agent，一个原生窗口。**

ycode 驱动你已经装好、已经登录的 Claude Code、Codex 和 ACP agent。<br>
会话、diff、编辑器、终端、git，加上每一轮的检查点，都在一个原生应用里，安装包只有 6 MB。

[English](README.md) · **简体中文**

[功能](#功能) · [Agent](#agent) · [平台](#平台) · [从源码构建](#从源码构建) · [开发](#开发) · [许可证](#许可证)

<br>

<img src="docs/images/readme/turn-diff.zh.jpg" alt="会话和这一轮的 diff 并排" width="100%">

</div>

## 为什么用 ycode

- **用你自己的 agent。** ycode 启动你本机已有的 agent 命令行，登录交给它们自己。在本机用不需要 ycode 账号，中间没有代理，也不碰你的 OAuth 凭据。
- **每一轮都能看、能批注、能退回。** 每一轮都在隐藏的 git ref 里留一个检查点：agent 改了什么一目了然，可以在 diff 上给它写批注，也可以回到任意一条消息之前。
- **多个 agent、多个项目同时跑。** 项目 Dock 用颜色标出每个项目在运行、等你、出错还是待验收，一眼就知道该看哪个。
- **原生、轻量。** 纯 C99，基于 [CUI](third_party/cui)。安装包 6 MB，冷启动约 200 ms，打开一万条的会话 34 ms。测量方法和数字见 [`docs/testing.md`](docs/testing.md)。
- **东西都在本机。** 项目、会话和密钥都在 `~/.ycode`，不经过云服务，也不收集数据。只有想从别的网络连回自己的电脑时，才用得上[平台](https://github.com/yaibest/ycode-platform)：用不用由你，它是开源的，可以自己部署，也可以用[我们运营的这一个](https://ycc.yai.best/)。它看得到账号、电脑的编号、IP 地址、连接的时间和字节数；看不到内容、会话密钥、配对口令和分享码，会话是端到端加密的。代码开源（Apache-2.0）。

## 功能

<table>
<tr>
<td width="50%" valign="top">

### 谁在等你，一眼就知道

每个项目在 Dock 上有一个图块，颜色就是状态：运行中、等你、出错、待验收。悬停看它的会话，点进在等你的那个，批准卡片就在眼前。

</td>
<td width="50%"><img src="docs/images/readme/dock-waiting.zh.jpg" alt="项目 Dock 和一个在等批准的会话"></td>
</tr>
<tr>
<td width="50%"><img src="docs/images/readme/annotate.zh.jpg" alt="在 diff 上写批注并发给 agent"></td>
<td width="50%" valign="top">

### 像审 PR 一样审 agent 的改动

打开这一轮的改动，在任意一行写批注。点“发给 agent”，这些批注就成了它的下一个任务。满意了就提交、推送，提交信息也可以让 agent 来写。

</td>
</tr>
<tr>
<td width="50%" valign="top">

### 对话旁边就是真正的编辑器

标签和分屏，67 种语言的语法着色，折叠、书签，Markdown 和 Mermaid 预览，CSV 表格，大文件只读显示出来的部分。agent 这一轮带进来的问题会列出来，旁边有“让 agent 修”。

</td>
<td width="50%"><img src="docs/images/readme/layout-a.zh.jpg" alt="IDE 布局：文件树、编辑器和会话"></td>
</tr>
</table>

<details>
<summary><b>更多功能</b></summary>

- **会话。** 流式回答、思考、工具调用、计划、权限请求，agent 自己的模式和模型都能选。一轮跑着的时候可以排队发消息或插话，也可以停下。会话会保存，重启后接着用，能按内容全文搜索。长会话不卡，因为只构建视口附近的部分。回复可以翻译，会话可以导出成 Markdown。
- **检查点和工作树。** 能回退的 agent（Claude Code、Codex）可以退回到任意一条消息之前。会话可以在自己的 git 工作树里干活：先在那里跑项目的准备命令，改完再带回你的分支。
- **Git。** 改动、暂存、分支、历史和单个提交的补丁。合并冲突可以一个个解决，也可以交给 agent。
- **终端。** 面板里是真正的 shell（libghostty-vt），支持 Kitty 键盘协议和图片。运行配置取自 `package.json`、`Makefile` 和 `.ycode/run.json`，每个配置第一次运行前都会先确认。
- **不靠语言服务器的检查。** 文件内检查（括号、JSON、YAML、TOML、重复定义、指向不存在的链接和 import），加上你本机已装的解析器（ruff、node、shellcheck、gofmt）。项目内跳转到定义、查找用法，用你装好的格式化器格式化。
- **Bot。** 有自己文件夹和 `AGENTS.md` 的 agent，按 cron 定时运行。关掉窗口后，托盘里的小程序照样跑。
- **远程。** 在同一个窗口里打开另一台电脑上的项目和会话：经 SSH、在同一个网络里直连，或者经平台（被连的那台电脑要在平台上登录账号）。经平台时，两台电脑能打洞就直接连，打不通才走平台的中转。
- **远程桌面。** 直连或经平台连上一台 Mac 或 Windows 电脑后（SSH 不行），可以在 YCode 里看到并控制它的屏幕。默认是关的，要在那台电脑上打开。
- **用量。** 按天、模型、项目统计 token 和费用，数据来自 agent 自己的会话日志；agent 报告套餐额度时也一并显示。
- **给 agent 的 MCP。** ycode 给 agent 提供一个 MCP 服务，一个会话可以读其他会话、开新会话、给它们发消息。
- **三种布局。** IDE（文件树和编辑器为主）、会话页（对话为主）、工作台，随时切换。
- **随你设。** 亮色和暗色主题，也可以从文件加载你自己的主题；快捷键可以改；中英文界面。

<p align="center"><img src="docs/images/readme/themes-wall.zh.jpg" alt="六套主题" width="90%"></p>

</details>

## Agent

ycode 只驱动**你自己安装、自己登录过、没有改动过**的 agent 命令行。需要 Node 的 agent，只有在本机找到 Node 和对应的命令行时才启用。

| Agent | ycode 怎么和它对话 |
|---|---|
| Claude Code | `claude`（stream-json） |
| Codex | `codex app-server` |
| Antigravity、OpenCode、Cursor、GitHub Copilot、Qwen Code、Goose、OMP | [ACP](https://agentclientprotocol.com) |
| 其他 ACP agent | ACP，命令由你指定 |

同一个 agent 可以配多个账号或供应商，叫作**档案**，比如第二个订阅或者一个第三方 API。API key 存在 `~/.ycode/agents.json`（权限 0600），只通过环境变量交给 agent，不会出现在命令行参数、数据库或日志里。

ycode 只提供 agent 原生支持的权限模式。自动应答审批是你的一个设置，ycode 不把它当成 agent 的一种模式来展示。

## 平台

| | 要求 | 状态 |
|---|---|---|
| macOS | 11 及以上，Apple Silicon | 主平台 |
| Windows | 10 及以上，x64；按用户安装，不需要管理员权限 | 预览：最近一次全量自测（2026-12-11）350 通过、0 失败、13 跳过 |
| Linux | glibc 2.28 及以上，x64 和 arm64 | 预览：安装包在 Debian 12 和 Fedora 41 上能装，自测通过 |

三个平台的数据都在 `~/.ycode`，设 `YCODE_DATA_DIR` 可以换目录。

## 从源码构建

```sh
git submodule update --init               # 只需一次：取 CUI 和我们自己的几个库
./tools/build-libghostty-vt.sh            # 只需一次：引入终端库（需要 tools/zig-*-0.17.*）
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON
cmake --build build -j8
./build/ycode
```

带 ASan 的调试构建大约慢 5 倍，平时使用请打 Release 包：

| 平台 | 命令 | 产物 |
|---|---|---|
| macOS | `tools/package-macos.sh`，加 `--dmg` 出磁盘映像（`make dmg`） | `build-release/dist/YCode.app`、`ycode-<版本>-macos-arm64.dmg` |
| Windows | `make windows`：`tools/package-windows.sh`（在 macOS/Linux 上用 MinGW-w64 + NSIS）或 `tools/package-windows.ps1`（在 Windows 上用 Visual Studio、CMake、NSIS 3.08+） | `build-release-win/ycode-<版本>-windows-x64-setup.exe` 和 `.zip` |
| Linux | `tools/package-linux.sh`（`make linux`），不在 Linux 上时用 Docker（glibc 2.28）构建，ARM 加 `--arch arm64` | `build-linux-x64/` 里的 `.deb`、`.rpm`、`.tar.gz` |

签名：设了 `YCODE_SIGN_ID` 和 `YCODE_NOTARY_PROFILE`，macOS 应用用 Developer ID 签名并公证，不设就是 ad hoc 签名。`YCODE_SIGN_CERT` 让 Windows 包用 signtool 签名。每个包里装了什么见 [`packaging/packaging.cmake`](packaging/packaging.cmake)。

<details>
<summary><b>字体和工作树</b></summary>

内置字体没有的字符取自系统字体，用到哪个字才去找哪个（CoreText、Windows 字体文件夹、fontconfig）。中文字体在启动时按你的语言（简体、繁体或香港）选好：macOS 上是苹方、冬青黑体或华文黑体，Windows 上是微软雅黑或正黑体，Linux 上是 fontconfig 给中文排第一的字体。想自己指定，设 `YCODE_CJK_FONT=<字体文件>`；要用 `.ttc` 里的某一个字形，再设 `YCODE_CJK_FACE=<PostScript 名或序号>`。

新的 git 工作树放在项目的 `.worktrees` 文件夹里（用 `.git/info/exclude` 排除在 git 之外），也可以在设置里换一个文件夹。设置 > 存储里能看到所有工作树和它们占的磁盘空间。

</details>

默认快捷键（macOS；其他平台把 ⌘ 换成 Ctrl）：<kbd>⌘N</kbd> 新会话，<kbd>⌘P</kbd> 打开文件，<kbd>⇧⌘P</kbd> 命令面板，<kbd>⇧⌘F</kbd> 在文件中查找，<kbd>⌘D</kbd> 改动，<kbd>⌘J</kbd> 终端，<kbd>⌘,</kbd> 设置。设置 > 快捷键里能看到全部快捷键，也能改。

## 开发

```sh
tests/run.sh          # 单元测试，然后用脚本化的 mock agent 跑全部自测场景（15–20 分钟；ONLY=<组> 只跑一部分）
tools/fuzz.sh 60      # 每个 fuzz 目标跑 60 秒（需要 brew install llvm）；tools/fuzz.sh replay 只回放种子
tests/bench.sh        # 性能预算：启动、内存、滚动、按键、长会话、大文件
```

自测会驱动真实的界面并保存截图：
`YCODE_SELFTEST=<git 仓库> YCODE_DATA_DIR=<临时目录> YCODE_SHOT_DIR=<临时目录> ./build/ycode`。
默认用 mock agent；设了 `YCODE_AGENT=claude-code`、`codex-cli` 或 `omp` 就会用真实的 agent，花你的额度。全部选项、预算和实测数字见 [`docs/testing.md`](docs/testing.md)。

这份 README 和官网上的截图都是生成的，不是手动截的：[`tools/site/media.sh`](tools/site/media.sh) 搭一个演示环境，在录制模式下跑写好的镜头（见 [`docs/site-media.md`](docs/site-media.md)）。

### 结构

core 是一个独立进程（`ycode --core`），拥有全部状态（项目、会话、检查点、agent 目录），也由它驱动 agent。窗口是客户端：数据以带版本的资源形式从 core 拿，操作以命令形式发回去，两边之间只传能序列化的消息。窗口关了，core 也能继续跑 bot。

代码是分层的，每一层只能 include 下面列表里在它上面的层，由 `tools/check-deps.sh` 检查。前四层是单独的库 [ybase](https://github.com/yaibest/ybase)，在 `third_party/ybase/src/`；其余在 `src/`：

```
base/     字符串、缓冲区、路径
text/     文档文本、撤销、匹配、正则表达式                    （纯库：不碰线程，不读文件）
syntax/   词法器、符号、作用域、跳转到定义                    （纯库）
os/       所有因平台而异的东西（子进程、PTY、废纸篓、唤醒 UI、字体、文件映射）
proto/    core 和 UI 之间的全部约定：消息、队列、连接
core/     core（服务端）：状态、SQLite、agent/、git/、fs/、term/      不 include client/、ui/
client/   窗口和手机应用共用的：远程连接、资源的副本                不 include core/、ui/
desk/     远程桌面在被控电脑上的进程                                不 include core/、client/、ui/
ui/       UI（客户端）：模型、look/、layout/、views/、editor/、term/、test/   不 include core/
```

第三方代码都是宽松许可证的 C 库，以源码形式 vendored：libuv、yyjson、SQLite、zstd、libnpf（远程连接），以及 libghostty-vt（预编译的静态库，C ABI）。[`CLAUDE.md`](CLAUDE.md) 写了每次改动都要遵守的规则和约束，[`docs/`](docs) 讲每个部分怎么实现，`src/core/core_internal.h` 和 `src/ui/ui_internal.h` 开头的表说明每个文件负责什么。

## 致谢

ycode 从这些项目学到了很多。它们的设计在这里统一致谢一次，`docs/` 里不再逐处注明。

- [T3 Code](https://github.com/pingdotgg/t3code)：布局、术语（environment、project、thread、turn、session、checkpoint），以及 provider 和检查点的做法。只参考设计，没有复用代码。
- [Orca](https://github.com/stablyai/orca) 和 [Cindy](https://github.com/makecindy/cindy)：工作树、bot 和它们的记忆、角色、技能、MCP 服务、agent 之间交接工作的做法。只读过设计，没有运行，也没有复用代码。
- [Winc](https://github.com/DEEIX-AI/Winc)：编辑器、语法高亮和大部分外观，从 `ad6d8bf`（2026-11-24）及之前的 Apache-2.0 版本翻译成 C。Winc 从 0.2.0（2026-11-28）起改用 GPL-3.0-or-later，这之后的版本一概没有采用。翻译过的文件全部列在 `NOTICE` 里。

Claude Code、Codex、Cursor 以及文中提到的其他 agent 是其各自所有者的商标。ycode 与它们没有隶属关系，也没有得到它们的背书。

## 许可证

ycode 使用 [Apache License 2.0](LICENSE)。[`NOTICE`](NOTICE) 注明了从 Winc 翻译来的代码，[`THIRD-PARTY-LICENSES.txt`](THIRD-PARTY-LICENSES.txt) 收录了内置的库、字体和图标的许可证。每个安装包都会装上这三份文件。
