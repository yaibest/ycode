# 子 agent 和后台任务

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 子 agent 的一行

- 子 agent（设计文档第 8 节，做法比原设计轻：不建子条目）：Claude 的 `Agent`（旧名 `Task`）工具、Codex 的 `collabAgentToolCall`（只有 spawnAgent 占一行）是种类 `agent` 的一行“已委派：描述 · N 次工具”；子 agent 自己的工具调用（Claude 带 `parent_tool_use_id` 的消息，2.1.319 不开 `--forward-subagent-text` 也会转发）由 `yc_ev_tool_note` 记成父条目 text 里种类之后的一行一个（最多 `YC_SUB_LINES` 行），展开时先列出这些步骤再是它交回的报告；子 agent 在后台跑时工具结果会先回来（只说它启动了），驱动按 `task_started` / `task_notification` 让这一行保持运行中直到结束。主 agent 的这一轮先结束时，这一行也不收尾（`yc_ev_tool_runs_on`，见 `agents-session.md` 的 G11）。

## Codex 的子 agent

- Codex 的子 agent 是同一个 app-server 上的另一个线程：较新的 codex（2026-11-27 实测）在主线程里发 `subAgentActivity` 条目（`kind` 为 started / interacted / interrupted / completed，`agentThreadId` 是子线程，`agentPath` 是模型起的名字如 `/root/ls_ok`，没有任务原文，也不发 spawnAgent），较老的发 `collabAgentToolCall` spawnAgent（`receiverThreadIds`、prompt），两种都认；它的通知带着自己的 `threadId`：驱动只把主线程的通知当作对话（`on_notification` 开头按 `threadId` 分流），子线程的工具调用记成那一行的步骤、最后一条消息是它交回的报告、它的 turn 结束时这一行才结束，流式文字、token 用量、计划等一概不进对话（2026-11-27 之前不分流：几个 agent 的文字交错，主回复被切成一词一段，子线程的用量也盖掉了主线程的）；`tests/mock_codex.py` 是照 app-server 写的假 Codex（自测 `YCODE_SELFTEST_CODEXSUB`）。

## 卡片

- 子 agent 的卡片（`chat.c` 的 `agent_card`）：行上是“已委派：描述 · N 次工具”，右侧是耗时和 token 数（`row_paint.meta`）。**有子线程（完整对话，见下）时点这一行直接在旁边打开它**，再点一次关上，卡片不在对话里就地展开（2026-12-10 用户要求：一个会话里不再多层展开）；箭头朝右，打开时转向下。没有子线程的（子线程之前的老会话、Codex 子 agent 再派的子 agent）才就地展开：最近 `AGENT_STEPS_SHOWN`（10）步画成和主对话一样的工具行（`step_phrase`：种类图标、时态文案），更早的收在“前面还有 N 步”后面，然后是按 markdown 渲染的报告。 卡片不折进工具调用的一组，也不随工具调用密度隐藏（2026-12-23，第 25 批：派出去的活始终看得见）。

## core 的记录和摘要

- core 为每个线程记着这一轮的子 agent（`yc_thread.subs`，最多 `YC_SUBAGENTS`，下一轮开始时去掉已结束的；`sub_track` 记开始和结束时间，驱动用 `yc_ev_tool_tokens` 报 token：Claude 取 `task_progress` / `task_notification` 的 usage，Codex 取子线程的 `thread/tokenUsage/updated` 总数），随 `EV_SUMMARY` 的 blob 发出（`@seq \t status \t 开始 \t 结束 \t 步数 \t token \t 描述 \t 当前一步`，和后台任务同一块，有子 agent 行时后台任务里 agent 那种去掉）；结束时把用时和 token 写进这一行条目 text 的第一行（`agent \t 秒 \t token`），老卡片也有。

## 活动条

- 输入框上方是一条“2 个子 agent 运行中 · 1 个后台任务”（`activity_bar`，取代原来的后台任务按钮），展开后每个子 agent 一行（描述、正在做的那一步、工具次数、耗时、token），点一行用 `ui_chat_open_agent`：有子线程就在旁边打开它的对话，同时 `ui_chat_reveal` 跳到它的卡片（展开它所在的折叠组，视图滚到它上方一点，连续几帧按量出的高度校正，卡片闪一下）；没有子线程的展开卡片本身；标题栏的状态带着子 agent 数，点它也开合这一条。Claude 的 `task_notification` 有 summary 时，如果工具结果只是“Async agent launched”，就用 summary 当报告。

## 跑腿的（`look_into`，第 26 批，2026-12-23）

ycode 自己的“去看一看”的子 agent，怎么派、怎么收在 `docs/agents-mcp.md` 的“`look_into`”。界面上和 CLI 自带的子 agent 放在一起，差别只有这些：

- **它没有自己的一行**：一次调用是一行（`views/ownrow.c`），“派了 3 个去查 · 2 个回来了”，展开后每个一行：项目、问题的第一句、用时、token；点一行在旁边打开它的对话（子线程）。全部回来后，展开的下面是带回来的话，按 Markdown 画。
- **活动条**：`EV_SUMMARY` 的子 agent 行多一个字段，是它的线程（没有行，seq 是 0；`ui_sub.thread`）。排队的开始时间是 0，写“排队中”。在跑的每半秒看一次步数，变了才发。
- **单独停一个**：在它自己的对话里停；答复里写“用户停的，别再派”。
- **不在会话列表里**，不算进“派出 N 个”，结束也不单独发通知。
- **作为消息到来的**（客户端等不了时）是一张报告卡片，正文去掉写给 agent 看的那几句（`card.body_at`）。
- 派得再多，留下的子线程也不超过 `yc_prune_children` 的数，旧的先删；还在外面的不删。

## 完整对话（子线程）

- 子 agent 的完整对话（第 2 档）：core 为每个子 agent 建一个子线程（`yc_sub_thread`：threads 行带 `parent` 和 `parent_seq`，即父线程和那一行；它的任务是第一条用户消息；文件夹、分支、agent 同父线程），驱动把子 agent 的文字、思考、工具调用和输出用同样的 `yc_ev_*` 报进去（Claude：带 `parent_tool_use_id` 的 assistant / user 消息，Agent 工具调用时建；Codex：spawnAgent 新开的线程，只为主线程直接派出的建，子 agent 再派的只在那一行记步骤），它结束时 `yc_sub_thread_end`；子线程没有会话、不接 prompt、不能回退，删掉父线程时一起删。`EV_THREAD` 的 ver、seq 带着父线程和行，UI 把它们放在 `M.subs`，不进 `M.threads`（会话列表、选中、默认 agent 等都看不到它们），`model_sub_thread` 按“父线程 + 行”找。点卡片的行（或活动条里它那一行）在对话右侧打开它（`sub_panel`，占 46%、至少 360，只读，同一套条目、分页、虚拟化，`items()` 在 "sub" 的 id 作用域里再用一次；它的用户消息上不画轮次分隔线）。对话和面板由 `ui/layout/split.c` 排（`ui_conversation_of`，box 是 `chat-area`）：开合 160 ms（`kit_fold_progress`，按线程分 id，切到一个面板开着的会话时直接是开的），面板按完整宽度排版、边长边露出，关的时候按 `ui_thread.sub_was` 继续画刚才那个；对话区窄于 `SUB_SIDE_MIN`（820）时面板盖住对话（split 的 `over`，对话随之淡出，关掉回到对话）。`tests/mock_claude.py` 是照 stream-json 写的假 Claude Code（驱动可以离线测，`run.sh` 的数据目录里叫 mock-claude），自测 `YCODE_SELFTEST_SUBAGENT`（点活动条那一行：面板打开、卡片不就地展开、跳到卡片，`revealed`；它的对话，`conversation`；关上后面板里什么都不构建，`closed`；结束时删掉自己的会话：新会话沿用最新会话的 agent，别让后面的场景用上 mock-claude）。

- **面板上方的子 agent 列表**（`chat.c` 的 `sub_list`，2026-12-18）：父线程有两个以上的孩子（原生子 agent 的子线程、它派出的会话）时，面板顶部列出来。以前它把这个线程有过的所有子 agent 都列上（按到达顺序，到 `SUB_LIST_ROWS` 24 个为止，更新的反而看不到），也没法移除，子 agent 一多就挤占对话。现在：默认折叠成一行“子 agent  12 · 2 个在跑”（按父线程记开合，`ui_thread.sub_list_open`，`kit_group` 的 160 ms 开合）；展开后在跑的在前、其余新的在前，最多 `SUB_LIST_SHOWN` 5 行高，其余滚动、只构建可见的行。已结束的原生子 agent 每行有 ×（“从列表移除”），头上有“清除已结束”（不含正在看的那个）：发 `CMD_THREAD_MARK` 的归档，core 的 `cmd_mark` 对子线程只接受归档这一种标记，存进 threads 行，重启后仍不列出；它的对话不删，卡片照样能打开它（打开时即使已移除也列在表里并选中）。移除正在看的那个会关上面板。派出的会话（J19）是正常会话，不在这里移除。自测 CODEXSUB：先是折叠的一行（`folded`），展开后两行（`listed=2`，截图 `codex-subagent-list`），移除另一个后只剩一个，列表不再出现（`removed`）。

## 后台任务

- 后台任务（设计文档第 9 节）：Claude 的 `background_tasks_changed`（整张表）、Codex 一轮结束时仍在运行的命令，驱动用 `yc_ev_background` 报成一行一个“id \t 种类 \t 描述”（最多 `YC_BG_TASKS`），随 `EV_SUMMARY` 的 blob 发出，agent 进程退出或会话关掉时清空；输入框上方一个“N 个后台任务 ▾”（`chat.c` 的 `background_bar`），列表里这个会话的行仍显示在跑。看输出和停止见下一条（F5）。自测 `YCODE_SELFTEST_BACKGROUND`（mock_claude 的后台 shell）。
- **运行了多久和时间上限**（2026-12-09）：core 按任务 id 记下第一次在 agent 的列表里看到它的时间（`state.c` 的 `yc_bg_state`：线程有后台任务时才分配，没有任务、结束的也过了展示时间就释放；id 按前 `YC_BG_ID - 1` 字节比，列表再来时同一个 id 沿用原来的时间）。驱动报的每一行是“id \t 种类 \t 描述 \t 标志 \t 输出文件 \t 上限”，`EV_SUMMARY` 补齐缺的字段再加上开始时间（msg.h）。**上限**是 Claude 的 Bash 调用带的 `timeout`（毫秒）：后台命令也按它被 Claude Code 杀掉。2026-12-08 用户的一个盯流水线的循环设了 3600000，正好一小时后 `killed`，后台任务条就消失了，这是“跑着跑着条没了”的原因。驱动在 assistant 的 `tool_use` 里记下（按 tool_use_id，`bg_lim`，环形 8 个），到 `task_started` 或它的结果（“with ID: …”）时对到任务 id 上。行的右边写“已运行 / 上限”（`12 分 3 秒 / 1 小时`），过了九成换警告色。开始时间是 ycode 看到它的时间：Claude 的后台 shell 一启动就在列表里，几乎就是真的开始；Codex 的是一轮结束时还在跑的命令，从那一刻算起，比命令实际开始晚一点。Codex 没有上限。
- **结束了怎样**：任务离开列表时不直接消失。core 把它放进“刚结束的”（最多 `YC_BG_ENDED` 个，`YC_BG_LINGER_MS` 8 秒），`EV_SUMMARY` 里是“!”开头的行；条上写“1 个后台任务刚结束”，行上写怎么结束的，最后一秒淡出。怎么结束的（`YC_BG_END_*`）由驱动报（`yc_ev_bg_ended`，在列表变之前或之后都行）：Claude 的 `task_notification` 的 status：`completed` 是完成，`failed` 是失败，`killed` / `stopped` 再按谁要停的分：我们发过 `stop_task` 的是“你停止了它”，agent 自己调过 `TaskStop` / `KillShell` / `KillBash` 的是“agent 停止了它”，其余是被杀；被杀的如果运行时间到了上限（差 3 秒以内）就是“到了时间上限”。agent 用 TaskStop 停掉的有时没有 `task_notification`（2026-12-08 的记录里见过），列表去掉它时驱动按同样的记录补报。Codex：后台命令的 item 结束时按它的状态报，我们停的是“你停止了它”；一轮进行中列表也去掉已经结束的命令（以前整轮都不更新）。**失败、到了上限、被杀、随 agent 进程结束**的，对话里留一条说明（`core-bg-*`，时间写成 `1:02:03`，core 不发英文）。
- **agent 进程结束时**：回退（Claude 的回退要重启进程）、新会话回退、强制停止、换 agent、删工作树、退出应用、进程自己退出，都会连带杀掉后台任务。现在统一由 core 的 `yc_bg_gone` 收尾（驱动的 `shutdown` 不再清列表），每个任务记成“随 agent 进程结束”并留说明。回退会删掉之后的条目，所以回退期间先把说明压住（`yc_bg_hold`），删完再写，不会被一起删掉。确认框也提前说：回退的确认框在会结束进程时（新会话，或 Claude）写“N 个后台任务会一起停止”；删除会话的对话框也写；有后台任务的普通会话删除前也弹这个框（以前直接删）。
- **停止先问一句**（2026-12-28 起 `kit_confirm`，之前是 3 秒内再点一次）：点 ■ 在旁边弹出“停止这个后台任务？”，写着它的命令，回车或“停止”才停。它就在点开输出的那一行旁边，容易误点：2026-12-08 有一个任务在空闲时被 `stop_task` 停掉，模型没动它，很可能就是误点。
- 自测 BGLIMIT（mock_claude 的 “with a timeout”：Bash 带 3000 的 timeout，到时 `killed`）：行上有上限、停止问第二次、结束后的行和说明、回退时随进程结束的行和说明（说明在删掉的条目之后）。截图 `bg-limit`、`bg-stop-confirm`、`bg-ended`。
- **输出和停止**（F5，2026-12-01）：一行是“id \t 种类 \t 描述 \t 标志 \t 输出文件”，标志 `s` 是能停止。Claude Code 的后台 shell 在工具结果里说 “Output is being written to: <路径>”，驱动记下（每个会话最多 `YC_BG_TASKS` 个，环形），列表变了或路径到了都把整张表连路径重发；点这一行展开它的输出：资源 `RK_BGOUT`（id 是会话，path 是任务 id，core 在 loop 上从会话的列表取路径当 extra，IO 车道读文件末尾 64 KB，从一整行开始），打开期间每秒重算一次，在高度跟内容走、最多 150 的滚动区里、滚到末尾。Claude 的停止（12-02）：Claude Code 2.1.319 有 `stop_task` 控制请求（`{"subtype":"stop_task","task_id":…}`，它自己的任务列表就用这个），驱动的 `bg_stop` 发它，行标 `s` 有停止按钮；结束由 `task_notification`（`status: stopped`）和新的 `background_tasks_changed` 报回来。用真实 Claude Code（haiku）跑过手动场景 REALBG：`sleep 120` 留在后台，列出、经 ycode 停掉、从列表消失，进程也没了。Codex 在 `initialize` 里打开 `capabilities.experimentalApi`（codex 0.172 上核对过：初始化、`thread/backgroundTerminals/list` 都正常），轮结束后仍在跑的命令标 `s`；点停止发 `CMD_BG_STOP`，驱动先 `list` 找到这个 itemId 的 processId，再 `terminate`。mock-claude 的后台 shell 真写一个输出文件，mock-codex 的 “background” 留一个命令在跑、认 list 和 terminate。自测 BGTASKS：Claude 的输出显示出来（截图 `bg-output`）、Claude 的和 Codex 的都被停掉（mock_claude 认 `stop_task`，“long” 的任务要 30 s 才自己结束）。完整命令（2026-12-09）：列表那一行只有描述（Claude 的 `description`）或截到 `YC_BG_WHAT` 160 字节的命令，行里的文字原来又只放得下 64 字节。现在每一行（在跑的、刚结束还没淡出的）都能点开：上面是完整命令（`RK_BGCMD`：id 是会话，path 是任务 id，core 在内存里答；没到之前先显示列表里那段），等宽、自动换行、能选中复制，放在最高 120 的滚动区里（高度跟内容走，边缘淡出）；下面是输出（有输出文件时，同前）。命令由驱动报给 core（`yc_ev_bg_command`）：Claude 在后台 Bash 调用发出时按工具调用 id 记下 `input.command`，拿到任务 id（工具结果里的 “with ID”，或 `task_started` 的 `tool_use_id`）时报上去；Codex 在命令开始时报 `item.command`（去掉外面的 `zsh -lc`）。core 每个会话最多留 `YC_BG_CMDS`（在跑的加刚结束的上限）条，每条最多 `YC_BG_CMD_MAX` 8 KB，超出截断并在末尾标 “ …”；任务还在列表里、刚结束、或命令报来不到 `YC_BG_LINGER_MS` 时保留，其余在 `yc_bg_prune` 时丢掉。命令只在点开时取，`EV_SUMMARY` 不变大。Claude Code 有时先发列表、过一会儿才发带这个 Bash 调用的消息（真实 haiku 跑出来的顺序之一），这时先显示描述，命令到了 core 让 `RK_BGCMD` 重算、行里换成全文。自测 BGTASKS 的 “long late”：mock 先列出任务、1 s 后才发调用，命令约 370 字节，检查打开后显示的是全文（`whole=1`）。REALBG 加了一项：打开那一行，显示的是 `$ sleep 120` 而不是 Claude 的描述（`command=1`；2026-12-09 haiku 跑过）。

## agent 交给程序守着的后台任务（第 30 批 R5a，2026-12-30）

设计：[`design/agent/tasks.md`](design/agent/tasks.md)（TK1–TK8）。agent 用 `start_task` 起一条命令，core 守着，结束了用一条消息叫醒那个会话；`check_task` 看、停。和上面那些 agent 自带的后台任务不同，它不随 agent 的进程走。

- **文件**：`core/agent/tasks.c` 是状态和怎么跑，`tasktext.c` 是给 agent 看的话和把输出变成文字（纯函数，`fuzz_tasktext`），`core/mcp/tasktool.c` 是两个工具，`core/storetask.c` 是 `tasks` 表（schema 50），`core/shrun.c` 是跑一条 shell 命令（从 `bot/watch.c` 拆出来的，两边用：自己的进程组、core 没了就结束整组的看门 shell）。
- **一个任务的三种样子**：等人答（ASKED）、在（ON）、结束（OVER）。跑一次的结束就是结束；隔一会儿看的退出码是 0 才算，126、127（没有这个命令）当场算没成，不傻等到期限。
- **在哪跑**：`yc_task_start` 取 `at_tree` 那个工作树的路径，没有才是 `yc_thread_cwd`（和 `look_into`、`create_worktree` 一样）；记在 `tasks` 表里，重启以后接着看的还在原处。
- **调用先等一小会儿**：跑一次的等 5 秒，看的等第一次看完（最多 20 秒），`YCODE_TASK_HOLD_SECS` 改（测试用）。这段时间里结束了，答复里说，不再发消息；调用断了没人等，改发消息。
- **要不要问**：完全访问（`yc_mode_full`）和 pi 直接跑；只读、计划拒绝；别的看这个项目同意过这条命令没有（`command_consents` 的 `YC_CONSENT_TASK`），没有就在会话里放一条审批（`ycode: start_task`，记号 `task:<编号>`），三个答案：允许一次、这条命令总是允许、拒绝。这一轮先结束了，问的作废。各家 CLI 自己对这两个工具的审批由 `yahost.c` 直接放过，免得问两次。
- **输出**：直接写进 `<数据目录>/tasks/<编号>.log`，隔一会儿看的写 `.look`，看完改名成 `.log`。在 IO 车道上读末尾，去掉颜色和光标控制、进度条只留最后一次画的，给 agent 4 KB。
- **告诉它**：`tasks.c` 的 `tell_it`。这一轮在跑就用 `yc_report_into` 插进去（`IT_STEER`，`resolved` 是 `YC_STEER_REPORT`，窗口靠它知道不是谁说的话）；ACP 的不插（`yc_takes_reports`），Codex 拒绝了（这一轮刚结束）由 `yc_ev_steer_failed` 退回队列，仍算报告。不行才走报告队列（`YC_CARD_ENDED` 的卡片带 `task`，`yc_queue_untask` 按它撤回）。
- **叫醒**：走报告队列（`yc_queue_report`，卡片种类 `ended`），所以上一轮刚结束 20 秒内的会等一下，几条合成一条。消息里的输出包在代码围栏里（给 agent 看的，也免得谁按 Markdown 画时把 `#`、`*` 当成标题和列表）；窗口用 `client/msgcard.c` 的 `yc_card_output` 去掉围栏，按等宽文字画。
- **结束了在对话里是一行，不是卡片**（`ui/views/msgcard.c` 的 `task_row`，2026-12-30 用户要求）：以前和别的会话的报告用同一种卡片，露出输出**开头**的 200 高，两张就占满一屏；用户库里 36 张有 23 张到了这个高度，而结果多在末尾，agent 下面的话也已经说了。现在一个任务一行（工具行：状态、标题、“后台任务 · 完成 · 用时”），一条消息里的几个在一个框里；失败、超时的下面多露最后 3 行有字的（`yc_card_tail`）；点开是命令、输出（最高 `TASK_OUT_H` 240，打开时停在末尾）、“发给 agent 的原文”。“完成”只看退出码，不在日志里找 “FAILED” 猜。标题太长时在右边的字前面截掉。手机端还是原来的画法。
- **窗口里**：`EV_SUMMARY` 的后台任务里，id 是 `yc:<编号>`，种类是 `shell` 或 `look`；`RK_BGCMD`、`RK_BGOUT`、`CMD_BG_STOP` 认得这种 id。那次调用的一行、审批卡片、结束的卡片，字在 `client/ownsay.c`、`ownask.c`、`ui/views/msgcard.c`，手机用同一份。
- **清单**：会话还有任务没结束就不算交活（`lead/push.c` 的 `behind`，没有 15 分钟上限）；报告里“真的跑过什么”算上任务（`lead/ran.c`，按任务开始时和最后一次改文件比先后）。
- **重启**：看的接着看，期限照原来的；跑一次的告诉它断了。窗口关了，有任务的 core 也不退。
- 测试：`ycode_core_unit` 的 `tasks`（`tests/core/test_tasks.c`，真的跑命令）、`tests/unit/test_tasktext.c`、自测 TASKS（`=2` 是重启以后）；真的 agent 手动跑 TASKREAL（`docs/testing.md`）。
