# bot：身份、事件、一次运行

[设计总览](../README.md) · 计划：[第 6 批](../../plans/06-bot.md) · 同组：[渠道接口和适配器](channel-interface.md)、[飞书](feishu.md)、[渠道一览、安全、界面](channels-security.md)

对照 Orca（`sources/orca`，只读调研；云端部分不在它的仓库里）。

## 是什么

bot = **一个常驻的身份**（自己的文件夹、人设、记忆）+ **能被外部事件叫起来**（定时、聊天里 @ 它、GitHub 事件、webhook）+ **把答复送回事件来的地方**。

> **12-02 改**：bot 和第 8 批的“角色”合成一个东西（[`../roles/roles.md`](../roles/roles.md) J7）。bot 的定义（人设、agent、模型、模式上限、技能、MCP）就是角色的字段，放在 `roles.json`；本文讲的文件夹、记忆、自动化、渠道合起来叫它的**家**，按需建。bot 在别的会话里被调用时是纯角色，不带记忆。下文里 `bots` 表、`SOUL.md`、第 5 步的说法以 J7 为准。

“身份”和“运行”ycode 的现有机制几乎都能直接承载。难的只有一件：**外部事件怎么到达一台不对外监听的桌面机器**。Orca 的答案是自己的云；ycode 没有云，也不为此建一个。

分三层，每层单独有用：

| 层 | 内容 | 需要 |
|---|---|---|
| 1 本地的 bot | 身份 + 定时和手动触发 + 运行记录 | 不需要任何网络接入 |
| 2 用“拉”接外部 | Telegram（长轮询）、GitHub（用已有的 `gh` 轮询通知） | 只要 `curl` 和 `gh` 子进程 |
| 3 长连接的渠道 | **飞书**（已定：WebSocket 长连接），以后 Slack | 一个 wss 客户端（`os/wss`：macOS、Windows 用系统的），见 [`channel-interface.md`](channel-interface.md) |

**和 Orca 不同的取舍**：Orca 的 bot 默认 full-access（bot 没设模式时沿用应用的 `nativeChatPermissionMode`，默认值是 `'full-access'`，`src/shared/settings/default-global-settings.ts`；12-02 核过）。ycode 里外部触发的运行**默认不放宽权限**，要批准的请求经原来的渠道发给主人。

## 已有的和缺的

| 需要的 | ycode 现在 | 差什么 |
|---|---|---|
| 常驻的后台进程 | core 是独立进程，窗口关了还在；没事做 600 秒后退出 | 有启用的 bot 触发时不退出（`busy` 加一条）；登录时启动和托盘菜单（[`product/tray-resident.md`](../product/tray-resident.md)） |
| 文件夹和人设 | 项目 = 文件夹；CLI 自己会读工作目录里的 `CLAUDE.md` / `AGENTS.md` | 一种“bot 项目”，ycode 负责种文件。**不改系统提示** |
| 对话和续接 | 会话、条目、休眠后续接 | 无 |
| 一轮进行中又来消息 | 队列 | 连续几条合成一轮（和多 agent 的 G41 共用） |
| 定时 | core 有每秒的定时器 | 日程的解析和“下一次是什么时候”；错过的策略 |
| 出站 HTTP | `curl -K` 子进程，NET 车道，密钥在 0600 的临时配置里（`providers.c`） | 长轮询要单独的车道（POLL） |
| agent 主动发消息 | ycode 的 MCP 服务，按会话的令牌 | 加工具 `reply` |
| 在别的地方批准 | 待答请求在摘要里；系统通知上已经能答复 | 发到渠道、把渠道的回答变成 `CMD_PERMISSION` |
| 密钥 | `agents.json`（0600） | 同样的做法存渠道的令牌 |
| 接收外部的推送 | 没有，也不对外监听 | 出站的 WebSocket 长连接（`os/wss`，新的平台能力）；仍然不对外监听 |

## 数据（core，新表）

```sql
bots(id, name, folder, project_id,      -- 它自己的“bot 项目”
     agent, model, mode,                -- 模式默认是这个 agent 的默认值
     paused, created,
     members TEXT,                      -- 谁可以问：每个渠道的用户 id 列表
     projects TEXT,                     -- 它可以去哪些项目里开会话（默认空）
     limits TEXT)                       -- 每小时最多几次运行等
bot_channels(bot_id, kind, config, secret_hint, state)   -- telegram / github / inbox / …
automations(id, bot_id, name, prompt, schedule, on_event, runs_in, grace_min, enabled, next_at)
bot_events(id, bot_id, channel, key UNIQUE, received, expires, state, thread_id, payload)
bot_runs(id, automation_id, event_id, thread_id, started, ended, status)   -- 每个自动化留最近 100 条
bot_outbox(id, event_id, channel, body, tries, next_try)
```

bot 是身份，自动化是“什么时候、让谁、做什么”，两者分开。

> **12-02 又改**：下面这段（11-30）被 [`../roles/roles.md`](../roles/roles.md) J7 取代。`bots` 表变成“家”的记录（`role_id` 唯一），`agent`、`model`、`mode` 删掉，`projects` 留着给“去项目里干活”用。
>
> **和第 8 批的关系**（11-30 定，见 [`../roles/roles.md`](../roles/roles.md) J7）：bot = 角色 + 文件夹、记忆、触发、渠道。`bots` 的 `agent`、`model`、`mode` 换成 `role_id`；不再有单独的 `SOUL.md`，人设就是角色的背景，**走系统提示**，这样 bot 去别的项目里干活（第 5 步）时人设也跟着；这取代上面“文件夹和人设”那一行的“不改系统提示”。第 8 批在本批之后：bot 先照这里做，第 8 批第 6 步再改成这个样子。

## 文件夹 `<数据目录>/bots/<folder>/`

| 文件 | 谁写 |
|---|---|
| `AGENTS.md` | ycode 生成，**每次启动前重写**。内容：你是谁、这个文件夹里有什么、怎么答复（最后一段话会被发回去；不想出声就以 `NO_REPLY` 结尾）、怎么记东西、安全规则。末尾引入 `SOUL.md` 和 `MEMORY.md` |
| `CLAUDE.md` | 一行 `@AGENTS.md` |
| `SOUL.md` | 人设，主人写 |
| `MEMORY.md` | bot 自己维护；超过 200 行时 `AGENTS.md` 里只引前 200 行并提示它整理 |
| `memory/`、`skills/` | 长的笔记、技能 |

- 文件夹是一个 git 仓库（创建时 `git init`）：checkpoint 照常工作，记忆被改坏了可以回退；主人在 Git 视图里看得到 bot 每次改了自己的什么。
- **bot 的文件夹就是一个项目的文件夹**：文件树、编辑器、终端、会话列表都不用另做。它和普通项目的区别只是“有一条 bot 记录指着它”，在列表里单独一组。

## 创建

- **只有人能建**（名字、agent、人设的几句话）。名字只允许字母、数字、空格、连字符和中日韩文字，不允许换行和路径字符（名字里的换行会伪造它文件里的内容）。
- **agent 不能建 bot，也不能改 `members`、`projects`、`mode`、渠道**：这些只有窗口的命令能改，MCP 工具里没有。
- 模板和导入放到最后。

## 所有触发都先变成一条事件

```
定时 / 手动 / 渠道的消息
  → bot_events：一行，带唯一的 key
  → 检查：谁发的、限速、是否过期
  → 开会话，或进已有会话的队列
  → 一轮结束 → 答复进 bot_outbox → 发出，事件标“完成”
```

| 方面 | 规则 |
|---|---|
| key | 来源自己的 id（Telegram 的 `update_id`、GitHub 通知的 id 加更新时间、定时是“自动化 id + 那次的时间”）。表上唯一，重复的直接丢：**这是不重复运行的唯一依据** |
| 状态 | 收到 → 运行中 → 完成 / 拒绝 / 过期 / 结果不明 |
| 重启 | 上次停在“运行中”的事件标成“结果不明”，**不重跑**，在运行记录里显示出来让主人决定 |
| 过期 | 人发的消息 24 小时，定时触发按自动化的宽限。过期的不运行，给来源回一句“没赶上” |
| 上限 | 每个 bot 排队的事件最多 200 条，超了拒收并回复；每小时的运行次数默认 20 |

## 定时

- **语法**：预设（每小时、每天几点、工作日几点、每周几几点）加 5 段 cron，带时区。**不做 RRULE**。
- 解析和“下一次时间”是 `src/text/cron.c` 里的纯函数，有 `test_cron` 和 `fuzz_cron`。
- core 每 60 秒看一次哪些 `next_at` 到了。
- **错过的**（core 没在跑、机器睡着）：只补最近的一次，而且要在宽限内（默认 12 小时），否则记“错过”。系统唤醒后先等 2 分钟（过期的定时器会比“恢复”事件先到）。
- 可选的前置检查：自动化带一条命令，退出码非 0 就跳过这次（不花 token）。这条命令来自主人的设置，仍按运行配置的方式确认一次。

## 一次运行

- **在哪个会话里**：渠道里的一个线程（Telegram 的一个聊天、GitHub 的一个 issue 或 PR）对应 bot 项目里的一个会话，按“渠道 + 地点”查。第一条消息开新会话，之后的进它的队列。自动化默认每次新会话，可以设成接着某一个。
- **运行中又来消息**：进队列；这一轮结束时把队列里连着的几条合成一轮（最多 8 条、32 KB）。
- **提示**：

  ```
  [ycode 事件：Telegram · 私信 · 2026-11-30T09:12+08:00 · 等了 3 分钟]
  问的人：张三（成员）
  <<<<
  ……对方的原文，最多 4096 字符……
  >>>>
  ```

  “问的人”是 ycode 按渠道给的用户 id 填的，**在围栏外面**；围栏标记比正文里最长的一串多一个（和交接文本的围栏是同一个函数，见 [`agent/handoff.md`](../agent/handoff.md) 的 G27）。会话里的用户条目存原文，画成带来源徽标的气泡。
- **答复**：一轮正常结束时，最后一条回复就是答复；以 `NO_REPLY` 结尾就不发。超过渠道的长度限制时按段落拆，总量超过 32 KB 就截断并注明。出错的轮次回一句固定的话，**不把错误原文发出去**。
- **运行中主动发**：MCP 工具 `reply(text, file?)`，只对“由事件触发的这一轮”有效，发到这个事件的来源；文件只能是 bot 文件夹里的，单个 10 MB。
- **发件箱**：答复先落盘再发，失败每 30 秒重试，24 小时后放弃并在运行记录里标出。
- **待答的请求**：把标题、详情、选项发到来源。**只有主人的回答算数**（成员不能替主人批准）；回答变成 `CMD_PERMISSION`。主人的桌面照常有通知和卡片，先答的生效。10 分钟没人答就拒绝这一个请求并告诉来源。
- **停止**：主人在渠道里发 `/stop` 等于 `CMD_CANCEL`。
- **模型**：用 bot 记录里的，不沿用主人上次在别处选的。
- **去项目里干活**：bot 的文件夹不是代码仓库。要它改某个项目，用调度（第 8 批，[`../roles/dispatch.md`](../roles/dispatch.md)）：`start_thread` 加一个 `project` 参数，只能是家里 `projects` 列出的，默认开工作树，完成时唤醒 bot（G41），bot 再把结果答复出去。派出去的子会话按被派的 bot 的配置跑，是纯角色，不带派活的 bot 的记忆（[`../roles/roles.md`](../roles/roles.md) J7）。

## 依赖

| 需要 | 来自 |
|---|---|
| 设置落盘（模型、模式固定用 bot 的） | [`agent/driver-turn.md`](../agent/driver-turn.md) G7 |
| `origin`、权限封顶、完成时唤醒、合并函数 | [`agent/multi-agent.md`](../agent/multi-agent.md) G40–G46 |
| 工作树的异步创建和删除 | [`worktree/`](../worktree/) 第 1、2 步 |
| NET 车道放宽、可取消 | [`stability/loop-deadlines.md`](../stability/loop-deadlines.md) C5 |

## 落地的七步

| 步 | 内容 | 测试 |
|---|---|---|
| 1 本地的 bot（已做 11-30，见 docs/bots.md；模型、模式的设置未做） | 记录和文件夹、bot 项目、`AGENTS.md` 的生成、创建界面、手动“问它” | 自测 BOT（建、问、记忆文件被改、重启后还在）；名字校验的单元测试 |
| 2 自动化和常驻（已做 12-01，见 docs/bots.md；Windows 托盘在第 7 批，首次定时时的登录提示未做） | `cron.c`、定时、错过的策略、运行记录、前置检查；core 常驻、登录时启动、托盘菜单（macOS 先） | `test_cron`、`fuzz_cron`；自测 BOTCRON（用 `YCODE_NOW` 之类拨快时间：按时触发、错过补一次、超出宽限记错过、重启不重复）；自测 TRAY |
| 2b 记忆（12-02 定，已做 12-02，见 docs/bots.md） | 受保护的记录、历史和撤销、等你确认（[`memory.md`](memory.md) M1–M3），排在渠道之前 | 自测 BOTMEM；`test_memlines`、`fuzz_memlines` |
| 2c bot 页（12-03 定，已做 12-03，见 docs/bots.md） | 主对话、旁支对话、动态、面板的五个标签（[`page.md`](page.md)） | 自测 BOTPAGE |
| 3 事件、渠道接口、Telegram | `bot_events`、去重、过期、限速、合并成一轮、`reply` 工具、发件箱、待答请求走渠道；**渠道接口和宿主**（[`channel-interface.md`](channel-interface.md)）、POLL 车道；Telegram 适配器 | 适配器的回放测试、宿主的上限测试；`tests/mock_telegram.py`；自测 BOTTG；`fuzz_telegram` |
| 4 飞书 | `os/wss`（macOS 用 Network.framework，Windows 用 WinHTTP）、`pbwire.c`、飞书适配器：长连接、心跳、回执、收发、卡片按钮（[`feishu.md`](feishu.md)） | `tests/mock_feishu.py`；自测 BOTFS；`fuzz_feishu`、`fuzz_pbwire`；真实应用手动跑一遍 |
| 5 去项目里干活（12-02 改：走第 8 批的调度） | 调度的 `start_thread` 加 `project` 参数、家里的 `projects`、完成时唤醒 bot；子会话是纯角色 | 自测 BOTWORK |
| 6 GitHub | 通知轮询、条件、评论答复 | 假的 `gh`（`YCODE_GH_CMD`）；`fuzz_ghnotify` |
| 7 以后 | 模板；从别的 bot 产品导入；每个 bot 自己的 MCP 清单；Slack（Socket Mode）；收件箱协议；渠道适配器做成外部进程的插件；bot 之间发消息 | |

第 1、2 步加起来是“能定时替你跑任务、有记忆的 agent”，不碰网络，风险最低。做完先用一段时间，再接 Telegram 和飞书。
