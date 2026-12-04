# 子 agent 和后台任务

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 子 agent 的一行

- 子 agent（设计文档第 8 节，做法比原设计轻：不建子条目）：Claude 的 `Agent`（旧名 `Task`）工具、Codex 的 `collabAgentToolCall`（只有 spawnAgent 占一行）是种类 `agent` 的一行“已委派：描述 · N 次工具”；子 agent 自己的工具调用（Claude 带 `parent_tool_use_id` 的消息，2.1.319 不开 `--forward-subagent-text` 也会转发）由 `yc_ev_tool_note` 记成父条目 text 里种类之后的一行一个（最多 `YC_SUB_LINES` 行），展开时先列出这些步骤再是它交回的报告；子 agent 在后台跑时工具结果会先回来（只说它启动了），驱动按 `task_started` / `task_notification` 让这一行保持运行中直到结束。主 agent 的这一轮先结束时，这一行也不收尾（`yc_ev_tool_runs_on`，见 `agents-session.md` 的 G11）。

## Codex 的子 agent

- Codex 的子 agent 是同一个 app-server 上的另一个线程：较新的 codex（2026-11-27 实测）在主线程里发 `subAgentActivity` 条目（`kind` 为 started / interacted / interrupted / completed，`agentThreadId` 是子线程，`agentPath` 是模型起的名字如 `/root/ls_ok`，没有任务原文，也不发 spawnAgent），较老的发 `collabAgentToolCall` spawnAgent（`receiverThreadIds`、prompt），两种都认；它的通知带着自己的 `threadId`：驱动只把主线程的通知当作对话（`on_notification` 开头按 `threadId` 分流），子线程的工具调用记成那一行的步骤、最后一条消息是它交回的报告、它的 turn 结束时这一行才结束，流式文字、token 用量、计划等一概不进对话（2026-11-27 之前不分流：几个 agent 的文字交错，主回复被切成一词一段，子线程的用量也盖掉了主线程的）；`tests/mock_codex.py` 是照 app-server 写的假 Codex（自测 `YCODE_SELFTEST_CODEXSUB`）。

## 卡片

- 子 agent 的卡片（`chat.c` 的 `agent_card`）：行上是“已委派：描述 · N 次工具”，右侧是耗时和 token 数（`row_paint.meta`）；展开后最近 `AGENT_STEPS_SHOWN`（10）步画成和主对话一样的工具行（`step_phrase`：种类图标、时态文案），更早的收在“前面还有 N 步”后面，然后是按 markdown 渲染的报告。

## core 的记录和摘要

- core 为每个线程记着这一轮的子 agent（`yc_thread.subs`，最多 `YC_SUBAGENTS`，下一轮开始时去掉已结束的；`sub_track` 记开始和结束时间，驱动用 `yc_ev_tool_tokens` 报 token：Claude 取 `task_progress` / `task_notification` 的 usage，Codex 取子线程的 `thread/tokenUsage/updated` 总数），随 `EV_SUMMARY` 的 blob 发出（`@seq \t status \t 开始 \t 结束 \t 步数 \t token \t 描述 \t 当前一步`，和后台任务同一块，有子 agent 行时后台任务里 agent 那种去掉）；结束时把用时和 token 写进这一行条目 text 的第一行（`agent \t 秒 \t token`），老卡片也有。

## 活动条

- 输入框上方是一条“2 个子 agent 运行中 · 1 个后台任务”（`activity_bar`，取代原来的后台任务按钮），展开后每个子 agent 一行（描述、正在做的那一步、工具次数、耗时、token），点一行用 `ui_chat_reveal` 跳到它的卡片：展开它和它所在的折叠组，视图滚到它上方一点，连续几帧按量出的高度校正，卡片闪一下；标题栏的状态带着子 agent 数，点它也开合这一条。Claude 的 `task_notification` 有 summary 时，如果工具结果只是“Async agent launched”，就用 summary 当报告。

## 完整对话（子线程）

- 子 agent 的完整对话（第 2 档）：core 为每个子 agent 建一个子线程（`yc_sub_thread`：threads 行带 `parent` 和 `parent_seq`，即父线程和那一行；它的任务是第一条用户消息；文件夹、分支、agent 同父线程），驱动把子 agent 的文字、思考、工具调用和输出用同样的 `yc_ev_*` 报进去（Claude：带 `parent_tool_use_id` 的 assistant / user 消息，Agent 工具调用时建；Codex：spawnAgent 新开的线程，只为主线程直接派出的建，子 agent 再派的只在那一行记步骤），它结束时 `yc_sub_thread_end`；子线程没有会话、不接 prompt、不能回退，删掉父线程时一起删。`EV_THREAD` 的 ver、seq 带着父线程和行，UI 把它们放在 `M.subs`，不进 `M.threads`（会话列表、选中、默认 agent 等都看不到它们），`model_sub_thread` 按“父线程 + 行”找。卡片展开后有“查看完整对话”，在对话右侧打开它（`sub_panel`，占 46%、至少 360，只读，同一套条目、分页、虚拟化，`items()` 在 "sub" 的 id 作用域里再用一次；它的用户消息上不画轮次分隔线）。`tests/mock_claude.py` 是照 stream-json 写的假 Claude Code（驱动可以离线测，`run.sh` 的数据目录里叫 mock-claude），自测 `YCODE_SELFTEST_SUBAGENT`（结束时删掉自己的会话：新会话沿用最新会话的 agent，别让后面的场景用上 mock-claude）。

## 后台任务

- 后台任务（设计文档第 9 节）：Claude 的 `background_tasks_changed`（整张表）、Codex 一轮结束时仍在运行的命令，驱动用 `yc_ev_background` 报成一行一个“id \t 种类 \t 描述”（最多 `YC_BG_TASKS`），随 `EV_SUMMARY` 的 blob 发出，agent 进程退出或会话关掉时清空；输入框上方一个“N 个后台任务 ▾”（`chat.c` 的 `background_bar`），列表里这个会话的行仍显示在跑。看输出和停止见下一条（F5）。自测 `YCODE_SELFTEST_BACKGROUND`（mock_claude 的后台 shell）。
- **输出和停止**（F5，2026-12-01）：一行是“id \t 种类 \t 描述 \t 标志 \t 输出文件”，标志 `s` 是能停止。Claude Code 的后台 shell 在工具结果里说 “Output is being written to: <路径>”，驱动记下（每个会话最多 `YC_BG_TASKS` 个，环形），列表变了或路径到了都把整张表连路径重发；点这一行展开它的输出：资源 `RK_BGOUT`（id 是会话，path 是任务 id，core 在 loop 上从会话的列表取路径当 extra，IO 车道读文件末尾 64 KB，从一整行开始），打开期间每秒重算一次，在高度跟内容走、最多 150 的滚动区里、滚到末尾。Claude 的停止（12-02）：Claude Code 2.1.319 有 `stop_task` 控制请求（`{"subtype":"stop_task","task_id":…}`，它自己的任务列表就用这个），驱动的 `bg_stop` 发它，行标 `s` 有停止按钮；结束由 `task_notification`（`status: stopped`）和新的 `background_tasks_changed` 报回来。用真实 Claude Code（haiku）跑过手动场景 REALBG：`sleep 120` 留在后台，列出、经 ycode 停掉、从列表消失，进程也没了。Codex 在 `initialize` 里打开 `capabilities.experimentalApi`（codex 0.172 上核对过：初始化、`thread/backgroundTerminals/list` 都正常），轮结束后仍在跑的命令标 `s`；点停止发 `CMD_BG_STOP`，驱动先 `list` 找到这个 itemId 的 processId，再 `terminate`。mock-claude 的后台 shell 真写一个输出文件，mock-codex 的 “background” 留一个命令在跑、认 list 和 terminate。自测 BGTASKS：Claude 的输出显示出来（截图 `bg-output`）、Claude 的和 Codex 的都被停掉（mock_claude 认 `stop_task`，“long” 的任务要 30 s 才自己结束）。
