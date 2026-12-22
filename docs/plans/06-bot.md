# 第 6 批：bot

> **12-23 改**：第 4 步（飞书）、第 6 步（GitHub）暂停；bot 的重做在[第 21 批](21-bot-assistant.md)。

[计划总览](README.md) · 前置：第 1 批（G7）；第 3 步起要第 2 批（C5）；第 5 步要[第 4 批](04-agent-worktree.md)的 4b

**已定（2026-11-30）**：bot 要做；渠道先 Telegram，再飞书（WebSocket 长连接）；渠道是“通用接口 + 适配器”；core 常驻时支持登录时启动，并且有托盘菜单。

## 目标

一个有身份和记忆、能定时或被 Telegram、飞书上的消息叫起来的 agent，在“纯 C、本地优先、没有自己的云、不放宽权限”的前提下。它在后台时，托盘里看得见、停得掉。

## 范围和顺序

| 步 | 内容 | 前置 | 设计 |
|---|---|---|---|
| 1 本地的 bot | 记录、文件夹、bot 项目、`AGENTS.md` 生成、创建界面、手动问它 | G7 | [bot](../design/bot/bot.md) |
| 2 自动化和常驻 | `cron.c`、定时、错过的策略、运行记录；core 常驻；**登录时启动；托盘菜单（macOS）** | 第 1 步 | [bot](../design/bot/bot.md)、[托盘和常驻](../design/product/tray-resident.md) |
| 2b 记忆（12-02 定，已做 12-02，见 docs/bots.md；“等你确认”计入“等你”没做） | 受保护的记录：行的类型、轮后放回和标来源、主人的改动、历史；`remember` / `forget`、等你确认；对话框里的记忆、撤销（M1–M3；整理 M4 以后） | 第 2 步 | [记忆](../design/bot/memory.md) |
| 2c bot 页（12-03 定，已做 12-03，见 docs/bots.md） | 主对话指针和换新、自动化跑进主对话、动态资源、“等你”计数（P1）；侧栏 bot 行和 bot 页（C、A）（P2）；面板的对话、动态、记忆、自动化、设置（P3）；自测 BOTPAGE（P4） | 第 2b 步 | [bot 页](../design/bot/page.md) |
| 2d 家也是项目、换 agent（12-12 定，已做 12-13，见 docs/bots.md 的 P5） | 工作台和 bot 面板占同一个位置；家里生成的 `AGENTS.md`、`CLAUDE.md` 只读；编辑器保存 `MEMORY.md` 算主人的；bot 的默认 agent、单个会话、单个自动化三层换 agent | 第 2c 步 | [bot 页](../design/bot/page.md) P5 |
| — | 用一段时间，再往下 | | |
| 3 事件、渠道接口、Telegram | `bot_events`、去重、发件箱、`reply` 工具、待答请求走渠道；**渠道接口和宿主**；POLL 车道；Telegram 适配器 | 第 2 步、C5 | [bot](../design/bot/bot.md)、[渠道接口](../design/bot/channel-interface.md)、[安全](../design/bot/channels-security.md) |
| 4 飞书 | `os/wss`（macOS 用 Network.framework，之后 Windows 用 WinHTTP）；protobuf 最小编解码；飞书适配器：长连接、收发、卡片按钮 | 第 3 步 | [飞书](../design/bot/feishu.md)、[渠道接口](../design/bot/channel-interface.md) |
| 5 去项目里干活 | `start_thread` 的 `project` 参数、完成时唤醒 bot | G40–G46、工作树第 1、2 步 | [bot](../design/bot/bot.md) |
| 6 GitHub | 通知轮询、评论答复 | 第 3 步 | [渠道和安全](../design/bot/channels-security.md) |

开工时先验证的：

- 第 1 步：Claude Code 认 `CLAUDE.md` 里的 `@AGENTS.md` 引入。
- 第 2 步：不链接 CUI 的托盘进程实际占多少内存；`SMAppService` 对开发证书签名的 app 的行为。
- 第 3 步：接口先按设计写出来，用 Telegram 和一个假适配器两个实现去验证它，不先写 Telegram 专用版再抽象。
- 第 4 步：把飞书官方 SDK 取到 `sources/` 下，逐项核对 [飞书设计](../design/bot/feishu.md)末尾“没验证的”那一表。先各写一个最小的连接程序验证 Network.framework 和 WinHTTP 的 WebSocket（二进制消息、自动 pong、大小上限、系统代理、最低系统版本）；哪个平台不行就改用 Linux 的那套库，接口不变。

## 完成标准

- 第 1、2 步：自测 BOT、BOTCRON、TRAY 通过；`test_cron`、`fuzz_cron`。登录后只有托盘和 core，没有窗口，没有 agent 进程；托盘“退出”在有 bot 时先确认。
- 第 3 步：自测 BOTTG 通过：非成员被拒；成员的消息开会话、答复送达；重复的 update 不重跑；运行中杀 core 后标“结果不明”且不重跑；批准只有主人能答。`fuzz_telegram`。
- 第 3 步另外：适配器不做 I/O（`check-deps.sh` 加一条：`core/bot/ch_*.c` 不得 include libuv、`os/` 和 `store`）；宿主的每条上限有测试。
- 第 4 步：自测 BOTFS（对着本地的假飞书）：同样的几条断言，加上重推的事件不重跑、断线后自动重连、凭据无效时不重试；证书不对的服务端连不上，且没有跳过校验的开关；`os/wss` 的一致性用例在 macOS 上全过；`fuzz_feishu`、`fuzz_pbwire`；用真实的飞书应用手动跑过一遍。
- 第 5 步：自测 BOTWORK；bot 不能去 `projects` 以外的项目。
- **安全底线逐条有断言**（[渠道和安全](../design/bot/channels-security.md)的表）：渠道令牌不在 agent 进程的环境、命令行、数据库、日志里；agent 的 MCP 工具改不了成员、项目、模式。

## 不做

- 不运营任何服务端；不对外监听端口。
- 外部触发的运行不默认跳过权限。
- 邮件、日历（要内置 OAuth）；Slack；收件箱协议和中转。
- 渠道插件（外部进程的适配器）：接口按能做来定，这一批不做。
- Linux 上的飞书：等第 7 批做 Linux 时 vendored libwebsockets 加 Mbed TLS，在那之前置灰。
- Linux 的托盘和登录时启动；Windows 的在[第 7 批](07-features-platform.md)平台线里做。
- 模板、从别的 bot 产品导入、每个 bot 自己的 MCP 清单、bot 之间发消息：以后。
- RRULE。
