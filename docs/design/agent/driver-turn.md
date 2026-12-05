# 驱动和轮次的生命周期（G1–G15）

[设计总览](../README.md) · 计划：[第 1 批](../../plans/01-correctness.md)、[第 2 批](../../plans/02-reclaim-deadlines.md)、[第 4 批](../../plans/04-agent-worktree.md)

## 判断

骨架是对的（驱动接口、按线程分流、进程回收），和 t3、Cindy 同一路。问题集中在**异常路径**：停止、续接失败、超时、意外退出、休眠后重启。

依据：来自对 `drv_claude.c`、`drv_codex.c`、`drv_acp.c`、`acp.c`、`state.c`、`core.c` 的只读审计。G3、G4、G13 的第一条对过源码，其余**动手前先看代码**。都没有运行复现。

## 四个统一的机制

单条修补之外，这一组实际是在补四个缺的机制：

### 1. 轮次代号（G1、G2）

每一轮一个代号 `t->turn_gen`：发消息时取号带进回调，停止时加一；回调里号对不上就丢掉这条消息。`CMD_CANCEL` 在没有轮次在跑时什么都不做。

### 2. 续接失败的统一兜底（G3）

三个驱动一致：续接失败（Claude：`system/init` 之前退出）→ 清掉会话 id → 对话里加一条说明 → `handoff_from = 0` → 同一条消息改用“全量交接”重发到新会话。t3、Cindy 都这样兜底。交接文本见 [`handoff.md`](handoff.md)。

### 3. 生效设置落盘（G7 = G60）

core 为每个会话记“当前生效的设置”（`config_json` 里各项的当前值）。进程结束时写进 `want_config` 并落盘，下次启动照 `apply_wanted` 生效。这同时解决“选择不随重启保存”。**权限模式变宽是安全问题**，所以排在最前。

> **12-05 读代码发现没补全**：写回只在 core 活着时发生，而 `config_json` 不落盘。core 崩溃后，以及 Claude 续不上会话（G3）重启时，模式、模型、强度仍会丢。由[派活链](../roles/chain.md) J59 补上（第 12 批第 1 步，已做 12-05；ACP “只有一个 `config_req` 位”也一起修了）。

### 4. 统一的“agent 没了”（G9）

一个 `yc_agent_gone(t)`：结束子线程、结算行和请求、清后台任务。三个驱动的退出回调都调它，不分运行中还是空闲。

## 条目

| 编号 | 问题 | 做法 | 级 |
|---|---|---|---|
| G1（已做 11-30） | 拍快照期间点停止，停不掉：`prompt_after_checkpoint`（`core.c:534`）只看会话还在不在。界面显示“已停止”，快照一完 agent 照样启动；这时再发一条就是两轮同时开始，Codex 和 ACP 会互相覆盖挂起的请求 | 机制 1 | P0 |
| G2（已做 11-30） | Codex：迟到的停止杀掉下一轮。没有轮次时 `drv_codex.c:950` 记下 `cancel_wanted`，下一条消息一开始就被中断；`turn/start` 出错后这个标志也留着 | 机制 1；`cancel_wanted` 只在“这一轮已发出、还没拿到 id”时才允许设，轮次开始失败和结束时清掉 | P0 |
| G3（已做 11-30） | Claude：续不上会话就再也发不出消息（`drv_claude.c:665–677`、`:696`）。带着 `--resume` 退出时没人清 `t->session`。触发：Claude Code 自己清理旧会话文件、项目文件夹改名、工作树被删。Codex 和 ACP 会退到新会话但不带上下文 | 机制 2 | P0 |
| G4（已做 11-30） | `drv_codex.c:812` 放错位置的 `free(s->steer_text)`：在 `skills/list` 的答复里释放却不置空。插话在途时这个答复到达 → 释放后使用，再在 824 行二次释放；`free_sess` 又不释放它 | 删掉这一行，在 `free_sess` 里释放 | P0 |
| G5（已做 11-30） | 对 agent 的请求都没有超时：`initialize`、`session/new`、`thread/start`、`turn/start`、`model/list`、Claude 的第一段输出，任何一个不回，会话永远停在“启动中” | 握手 30 秒、开会话 60 秒、`turn/start` 的答复 30 秒；超时就结束进程并以错误结束这一轮（带 stderr 的尾巴）。“运行中没有任何输出”不设超时，只在标题栏显示“N 分钟没有动静” | P1 |
| G6（已做 11-30） | 开会话失败后下一条消息卡住（Codex、ACP）：出错时结束了这一轮但进程还活着、阶段没到就绪，下一条消息被存起来永远不发。ACP 回“需要登录”是典型情况，而 `authenticate` 没实现 | 开会话出错就结束进程并复位阶段。ACP 的 `authMethods`：先做到把“这个 agent 要你先登录：在终端里运行 X”显示出来 | P1 |
| G7（已做 11-30） | 休眠、强制停止、崩溃后模式、模型、思考强度丢失。Codex 续接时显式带 `on-request`（`drv_codex.c:59–63`、`:260`），“untrusted”的会话空闲 30 分钟后变宽；Claude 重启时不带 `--permission-mode`、`--model`、`--effort` | 机制 3 | P0 |
| G8（已做 11-30） | 回退的状态只在内存里：Claude 的 `resume_at` 不落盘，回退后重启 core，agent 又记得被回退掉的几轮。Codex 的 `drv_rollback` 在 `thread/revert` 答复之前就返回成功。`limit_until` 也不落盘，重启后“到点自动继续”不再发生 | `resume_at`、`limit_until`、`limit_item` 进 threads 行。Codex 的回退等答复：成功才截断条目和恢复文件，失败就什么都不动（并退到通用回退，G28） | P1 |
| G9（已做 11-30） | 进程意外退出留下的状态：子 agent 的线程一直是“运行中”；空闲时退出，运行中的子 agent 行和待答请求不清，`busy()` 因此让 core 一直不退 | 机制 4 | P1 |
| G10 | 父轮次结束时把还在后台跑的子 agent 标成“跳过”（`state.c:801–807`） | 结算时跳过驱动标了“后台”的行 | P2 |
| G11（已做 12-04） | Claude：`result` 不和发起它的那条消息对应。CLI 自己开一轮时输出出现在一个“空闲”的会话里，没有停止按钮；这时用户发的消息会被第一个 `result` 提前结束。另：后台子 agent 在主轮结束时被当成“没收尾的工具”标成完成（Claude、Codex 都是） | 三个驱动：空闲时收到主 agent 的输出（Claude 的 assistant / stream_event，Codex 主线程的 `turn/started`）就开一轮“agent 自己发起的”（`yc_ev_turn_unasked`），它的结束只结束它；没有轮次时到的 `result` / `turn/completed` 不结束任何轮。后台子 agent 的行由驱动标 `yc_ev_tool_runs_on`，主轮结束时不收尾。ACP 协议里没有自己开的一轮；轮结束后还报的工具同样标成继续。mock 两种都有，自测 BGAGENT | P1 |
| G12（已做 11-30） | 退出要等两条管道都读到结尾才上报（`acp.c:47–59`）：一个活下来的子孙进程拿着 stdout，崩溃就永远报不出来 | 进程退出后给管道 2 秒，到时关闭并上报 | P1 |
| G13 | 上限不起作用或悄悄丢：`drv_claude.c:574` 的 `listed++ == YC_BG_TASKS` 只跳过第 33 个，之后的照加；`agents[16]`、`CX_SUBS 16`、`YC_SUBAGENTS 16` 满了以后的子 agent 被提前标完成或不显示 | `>=`；满了的显示“还有 N 个”，不标成完成 | P2 |
| G14 | 各驱动的能力差异没有告诉界面（见下） | 能力位 | P2 |
| G15 | 进程内模式不忽略 SIGPIPE；往 agent 的 stdin 写没有上限、写错误被忽略；驱动里还有英文原话（`drv_claude.c:674`、`drv_codex.c:730`、“Expired”“Withdrawn”） | 启动时统一忽略 SIGPIPE；写错误当作进程已死；文字换成 `YC_T` | P3 |

## G14：能力位

CLAUDE.md：“能力如实声明”。现在只有“回退”有标志。

- 驱动接口加一个能力位集合：插话、回退、MCP、图片、压缩、休眠、能续接。随 `EV_THREAD` 发，界面按它显示或置灰。
- 休眠按“能续接”位判断，不再按驱动类型写死（`core.c:337`）。
- 各自要修的：
  - ACP：老式的 `modes` / `session/set_mode` 不处理；只有一个 `config_req` 位，连着改两项第一项被忽略。
  - Claude：`AskUserQuestion` 只答第一个问题，没有多选和自由输入 → 画成完整的表单（已做 12-04，Codex 的 `request_user_input` 一起，见 `docs/agents.md` 的“agent 向人提问”）；上下文大小写死 200000；`set_config` 先改显示、出错不回滚 → 等答复。
  - Codex：表单请求按默认值自动填（布尔一律 true）→ 交给用户；沙箱固定 workspace-write；没有实时的命令输出。

## 查过没问题的

Codex 按 `threadId` 分流、Claude 按 `parent_tool_use_id` 过滤，子 agent 的结束不会结束父轮次；运行中删除会话是安全的；排队自动发送和用户发送不会重复开轮；休眠会避开有待答请求、排队、后台任务、限额等待、子 agent 的会话；停止会先答复待答的请求；stderr 有 4 KB 的尾巴、进程会被回收、杀进程是先 TERM 进程组、3 秒后 KILL。

## 没验证的

- G11 依赖 Claude Code 的实际行为，没有观察到。
- G7 里“Codex 续接后变宽”是按代码推出的，没有用真实的 Codex 验证。改完用 `YCODE_AGENT=codex-cli` 跑一次。
