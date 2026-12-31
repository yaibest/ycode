# 运行中的会话：排队、插话、停止、额度、通知、休眠、导入、换 agent

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 排队和插话

- **运行中的会话**（`research/ycode-竞品差距与借鉴.html` 第 4 节，2026-11-27）：agent 运行时发的消息默认排到这一轮之后（`PREF_FOLLOWUP`，⌘↵ 用另一种；CUI 的 `cui_composer_opts.send_while_busy` 和 `CUI_COMPOSER_ALT`），也可以插进正在进行的这一轮（`CMD_PROMPT` 的 i1 为 1；驱动的 `steer`：Claude 在这一轮进行中再写一条 user 消息，实测会被这一轮读到；Codex 用 `turn/steer`，带 `expectedTurnId`，这一轮已结束时返回错误，`yc_ev_steer_failed` 改为排到队首；ACP 的 agent 在 `initialize` 声明了插话（omp 的 `_meta.steering.supported`，第 15 批第 4 步）时一轮进行中直接发 `session/prompt`，没声明的照样排队；“/”命令不插话）。插进去的是条目种类 `IT_STEER`（不算新的一轮）。队列在 core（每线程最多 `YC_QUEUE` 条，存在 threads 行的 `queue` 列），`EV_QUEUE` 发给 UI，对话末尾画成带编辑 / 删除 / 立即发送的气泡；一轮正常结束自动发下一条，停止或出错后暂停，按“继续”（`CMD_QUEUE` 的 `YC_QUEUE_RESUME`）。重启后：2026-12-05 起（J50、J56）只在“人停过、出错过”（`threads.queue_held`）或这一轮被中断时还暂停，其余的在环境就绪后照常发（以前一律暂停）。
- **一句话是谁说的，走到哪里都带着**（2026-12-28）：来源（`YC_FROM_*`）和卡片跟着消息进队列、进库（`queue` 列每条的 `from`，`yc_queue_read` 读回来；以前存的没有它，有卡片的算 agent 的、其余算人的）、进插话（`IT_STEER` 的 `input` 放卡片，和用户条目一样），没插进去退回队列、点“立即发送”时也不丢。别的会话用 `send_to_thread` 插进来的话在对话里是卡片，上面一行小字“插话”（`chat.c` 的 `steer_item`、`msgcard.c`）；交接（`agent/handoff.c` 的 `yc_item_carded`）、清单认原话、按 ↑ 翻以前发过的，都不把它当成人说的。自测 DRIVEN 的 `put_in`，core 单元 `whose`。

- **发送前翻译**（2026-12-10，`docs/chat-review.md` 的“发送前翻译”）：`cmd_prompt` 先记下消息（条目、turn、`TH_STARTING`），要翻的话等翻完（`agent/sendtr.c`）才 `prompt_send` → `turn_go`；插话也先翻再插。翻译失败的消息还没发出去时，新消息进队列并暂停，失败的那条重试或发原文后队列才继续。

## ycode 退出时被中断的一轮（J50、J56，第 12 批第 3 步，2026-12-05）

- **记下来**：一轮开始时（`cmd_prompt` 的 `t->turn++`，agent 自己开的一轮在 `yc_ev_turn_unasked`）把轮次号写进 `threads.turn_open`（schema 28），结束时（完成、出错、停止，`yc_ev_turn_ended`）清掉；都是小写入。退出程序时三个驱动都不结束这一轮（`CORE.quitting`），所以正常退出和崩溃一样留着它。只记顶层会话（子 agent 的线程不记）。
- **启动时**：环境就绪后（`env_arrived` 末尾的 `restart_chain`，一次）对 `turn_open` 不为 0 的会话发内部命令 `CMD_INTERRUPTED`，它要条目，所以先读进来（`yc_thread_defer`；读入时 `stale_fix` 已把当时在跑的工具标成“跳过”、没答的审批标成“过期”）。`interrupted_found`：
  - 从这一轮的条目里找“跳过”的工具和“过期”的审批，加一条说明（`IT_INFO`，`title` 是 `interrupted`；`core-turn-interrupted` / `-tool` / `-ask`），会话标成 `interrupted`，队列暂停；
  - 是被调度的（`driven`，没关报告）：给发起它的会话排一条报告（卡片种类 `interrupted`，英文写明当时在做什么、“要它接着做就 `send_to_thread` 它 continue，不要了就 `stop_thread` 或告诉人”），由主会话决定；
  - 再重启一次时，如果最后一条已经是这条说明，不再加。
  - 其余的会话：队列里有东西又不该暂停的，环境就绪后照常发；`cap_wait` 的照常等名额，按原来排的先后（`docs/agents-mcp.md` G46）。
- **继续**：说明下面的“继续”（只在它还是最后一条时出现，`chat.c` 的 `info_item`）发 `CMD_CONTINUE`：用平常的路恢复会话，发 `YC_CONTINUE_TEXT`（“Continue where you left off. The app was restarted…”），对话里是一张 ycode 的卡片（种类 `continue`），不是人的话；这一轮结束后队列照常发。人或主会话（`send_to_thread`）不点“继续”而直接发消息也行：那条消息前面会附上 `YC_CONTINUE_NOTICE`（说明 app 重启过、工具被切断、审批过期），只附一次。
- **链状态落盘**（J56）：`queue_held`、`report_quiet`（`notify: false` 和接管）、`driven_turns`、`cap_wait` 进 threads 行（schema 28），`yc_chain_save` 在它们变的地方（`queue_emit` 的末尾、接管、`send_to_thread`、人说话、等名额）写，值没变不写；启动时读回。
- **窗口里旧条目的版本**：新的 core 的条目版本从 1 重新数，窗口里先前读过的条目版本更大，新 core 读入时改成“过期”的审批因此一直画成还能点的样子（RESTARTCHAIN 的截图里看到的）。现在 `EV_HELLO` 换了 epoch 时，窗口把手里条目的版本清零（内容留着，不出空白），新的页一来就换上。
- **真实 CLI 核过**（开工前，见 `docs/design/roles/chain.md` J50）：Claude Code、Codex（app-server）、omp（ACP）被切断在工具调用中间后都能照常接回、继续。
- **自测 RESTARTCHAIN**（第 10 组，socket）：mock Claude 开一个子会话（mock ACP，等审批），人自己的会话也在等审批，杀掉 core。新 core 上：两个都有中断说明、审批画成已过期、主会话收到“被中断”的卡片；人点“继续”，mock ACP 记着是恢复的会话、收到继续的话；子会话继续后做完，主会话收到它的报告（截图 `interrupted-note`）。
- **没做（排到第 5 步）**：自动化跑到一半被中断的那次运行（bot 的“重启后继续没做完的运行”开关、运行记录写“中断后继续 / 中断，没有继续”）。它要改 bot 对话框，和第 5 步的“自动模式”放在一起做；在那之前照旧标“不知道结果”。

## 花了多少（J54、J60b，第 12 批第 4 步，2026-12-05）

- **驱动报一轮的用量**（`yc_ev_spent`，`yc_spent`：输入、输出、缓存读、缓存写、美元，美元 < 0 表示没说）：
  - Claude：`result` 的 `usage`（这一次的）；钱是 `total_cost_usd` 和上一次的差（它是这个进程的累计，续接后的进程从 0 数，`cost_seen` 跟着进程）。
  - Codex：每条 `thread/tokenUsage/updated` 的 `last` 是一次请求的，这一轮里加起来（`cachedInputTokens` 算在输入里，拆成缓存读），`turn/completed` 时报；Codex 不说钱。
  - ACP：`session/prompt` 的答复里的 `usage`（omp 给 `inputTokens`、`outputTokens`、`cachedReadTokens`，输入不含缓存）；钱没取（`usage_update` 的 `cost` 是不是累计没核实）。
- **core**：加进这一轮的（`turn_spent`，一轮开始时清零）和这个会话一共的（`spent`，threads 行，schema 29，一行文字 “in out 缓存读 缓存写 美元”）；`EV_USAGE` 多带它自己一共的 token（`ver`）、它启动的会话一共的（`base`，core 算好）、两者的钱（`s2`、`s3`）。子会话一轮结束时，发起它的会话的 `EV_USAGE` 也发一次。
- **给 agent**：报告开头一行（`yc_thread_facts`）：“model …, effort …, context 45K of 272K (17%), this thread spent 1.2M tokens (0.40 USD), the turn took 3m 10s”，没有的省掉；`list_threads` 里它启动的会话每行后面也是这一行。
- **给人**：标题栏的上下文悬停多两行“这个会话一共”“它派出去的会话一共”；报告卡片头部写这一轮的 token（和钱），会话一共的比这一轮多时再写“一共 N”（J60b）。
- **自测**：REPORTCARD 的第二行结果 `chaininfo`（计划里叫 CHAININFO）：每张卡片这一轮的 token 等于那个子会话报的、主会话的“派出去一共”等于子会话之和、报告里有“this thread spent 150 tokens”、主会话自己也记了。mock ACP 的快答带 `usage`（150）。
- **真实 agent**（REALKEEP 末尾打出 `spent`）：Claude Code（haiku）两轮 88K（多是缓存读）、0.09 USD；Codex（gpt-6-luna，`yu1` 档案）两轮 58K、没有钱；omp（gpt-5.6-luna）两轮 115K。

## 没人在时的请求：到时拒绝（J52，第 12 批第 5 步，2026-12-05）

- **哪些会话**：被别的会话驱动的（`driven`），或者这一轮是自动化、渠道起的（`turn_from` 是 `YC_FROM_AUTO` / `YC_FROM_CHANNEL`）。人自己的会话照旧一直等，J12 那种 ycode 直接替人开的会话也算人自己的（它没有 `driven`）。
- **多久**：设置 `agents.unattendedAsk`（分钟，默认 30，1–1440，设置的“Agent 工具”一组）；测试用 `YCODE_UNATTENDED_SECS`（秒）。请求建出来时记下 `asked_at`（core 的时钟），core 每秒的 tick（`check_unattended`）看这些会话最后 64 条里没答的请求。
- **到时**：选它的“拒绝一次”（没有就“总是拒绝”，都没有就取消）照常答复（`cmd_permission`），原因告诉 agent：Claude 放在 deny 的 `message` 里（`yc_answer_reason`）；Codex 和 ACP 的拒绝不能带话，在这一轮里插一句（Codex 能插话，ACP 排到这一轮之后）。对话里加一条说明（`core-unattended-refused`），是自动化的运行就记进运行记录的备注（`yc_autos_note`）。
- **自测 UNATTENDED**（第 8 组，`YCODE_UNATTENDED_SECS=3`）：mock Claude 开的子会话和人自己的会话都在等审批；子会话的到时被拒、有说明、接着做完、主会话收到报告；人自己的那个还在等。
- 没核：Claude 的拒绝原因只改了 deny 里那句话的内容，没有用真实 Claude 跑（要让真实的子会话卡在审批上）。

## 会话的“YCode 代为同意”（第 15 批第 1、2 步，2026-12-11）

设计在 `docs/design/agent/auto-approve.md`（AA1–AA9）。一个会话自己的开关：开着时 agent 来要权限，ycode 按“允许一次”替人答，卡片上写“YCode 代为同意”（`core-session-approved`）。它不是 agent 的权限模式。

- **存哪**：threads 的 `auto_approve` 列（schema 35，`yc_store_set_auto`），`yc_thread.auto_approve`；没放进 `want_config`。改动是 `CMD_SET_CONFIG` 的保留 id `_auto`（`YC_AUTO_OPTION`，s2 是 "1" / "0"），core 在调驱动之前拦下（`core.c` 的 `set_auto`），从不交给 agent；草稿的选项（`CMD_NEW_THREAD` 的 s4）里的 `_auto` 由 `take_auto` 取出并删掉，在角色之后判断（角色的模式上限低于“全部放行”时不开，toast `core-role-mode-ceiling`）。每个新会话默认关，不进选择记忆。`start_thread` 派出去的会话（`yc_new_thread` 带 origin）照抄发起者的开关。
- **代答**：`yc_permission_auto` 的条件从“bot 自动模式的运行链”放宽为“运行链或会话的开关”：只选 `allow_once`；**问人的问题（表单，`YC_QUESTIONS_KEY`）一律不代答**（以前 bot 的自动模式会选表单单选题的第一项：表单的选项也标成 `allow_once`，这次一起改了）；“仍要问的”在运行链里用 bot 自己的列表，会话开关用设置 `agents.stillAsk`（逗号或换行隔开，最多读 `YC_STILL_ASK_LINES` 行，在标题和请求文字里不分大小写找）。打开的那一刻，正在等的请求（最多 64 个）立即过一遍。计数 `auto_approved` 在内存里。
- **给 UI**：`EV_SUMMARY` 的 base：`YC_SUMMARY_AUTO` 是开关，`YC_SUMMARY_AUTO_SHIFT` 起是代答次数（最多 `YC_SUMMARY_AUTO_MAX`），`ui_thread.auto_approve` / `auto_count`。草稿的开关只在 UI（`ui_thread.auto_approve`），`model_draft_choices` 发出时写成 `"_auto": "1"`。
- **界面**（`composer.c`，只给 ACP 的 agent：Claude、Codex 有自己的全部放行模式，pi 不问权限）：模式块的菜单在 agent 的模式下面隔一条线，一项“YCode 代为同意”（打勾），开着时模式块写“Ask · YCode”（中文“· 代答”），悬停提示写代答了几次；没有模式块的 agent 单独一个选择块，菜单里是同一项。**等审批时输入框被审批卡片占着**，所以卡片的 ▾ 里也有“以后由 YCode 代为同意”（`chat.c` 的 `ask_card`）。打开前确认一次（`ui_auto_dialog`，`kit_dialog`），可以勾“不再提醒”（`agents.autoApproveTold`，`PREF_AUTO_TOLD`，没有设置行）；关掉不确认。设置的“协作”一组有“仍然问我的”（`PREF_TEXT_STILL_ASK`，一行文字）。
- **自测** SESSIONAUTO（mock ACP，900×700）：草稿带 `_auto` 建的会话，写文件被代答、卡片写着、次数 1、mock 没收到 `_auto`；另一个会话等审批时从卡片的 ▾ 打开、确认后立即代答；“仍然问我的”写了 `mock-output` 后照样问；mock Claude 的会话不提供。截图 `session-auto-confirm`、`session-auto-menu`。

## 停止和强制停止

- 停止请求 `YC_STOP_GRACE`（15 s，测试用 `YCODE_STOP_GRACE`）后线程还在跑就标“无响应”（`EV_STATUS` 的 i2），输入框上方出现“强制停止”（`CMD_FORCE_STOP`：驱动 `shutdown`，杀进程组）；Codex 在这一轮还没有 id 时收到的停止先记下，拿到 id 再发。

## 额度和限额后自动继续

- 额度：Claude 的 `rate_limit_event`、Codex 的 `account/rateLimits/updated` 统一成窗口列表（`yc_ev_limits`，按 agent 缓存在 `RK_AGENTOPTS` 的 `limits:<agent>`），状态栏显示“5h 34% · W 77%”（缩写规则见 `docs/ui.md`）（第 13 批起状态栏读 `RK_QUOTA`：同一份窗口，再加 API 供应商查到的；见 `docs/usage.md`）；Codex 的那个通知只在变化时来、而且是**稀疏的**（只带变了的窗口，schema 说要合并进最近一次 `account/rateLimits/read` 的结果），所以线程打开时先发一次 `account/rateLimits/read`（API key 登录时它报错 “chatgpt authentication required”，什么也不说），每个会话记着两个窗口，通知只更新它带的那个（2026-12-02 之前是整个替换，只带 primary 的通知会把每周的窗口弄丢；mock 的普通通知现在是稀疏的，LIMITS 的 “week 81%” 来自 read）；撞限额（Claude：`rate_limit_event` 为 rejected 且这一轮出错；Codex：`usageLimitExceeded`）时错误条目的 input 带 `continue_at`，到重置时刻加 `YC_LIMIT_MARGIN`（60 s，测试用 `YCODE_LIMIT_MARGIN`）后，如果期间没发过消息就自动继续（这一轮有产出发“Continue where you left off.”，没有就重发原消息），错误下面可以“不用了”（`CMD_NO_AUTO_CONTINUE`）。

## 系统通知

- 系统通知（`os/notify.h`，`PREF_NOTIFY`）：一轮完成、出错、等你批准，只在你没看着这个会话时发；只有一条请求在等时通知上有“允许一次 / 拒绝”，在通知上答复和点卡片一样（`view.c` 的 `notifications`）。macOS 用 UNUserNotificationCenter，**只在 app 包里有**（直接跑 `build/ycode` 没有 bundle id，不发），Windows、Linux 还是空实现（`notify_other.c`）。
- **通知带着是哪台电脑的**（2026-12-28）：会话、项目的号每台电脑各记各的，窗口连着另一台时，通知的 id 后面加 `@<环境>`（`view.c` 的 `post`）。换环境前把这台电脑发过的都收走（`ui_notify_leave`，记着最近 `NOTES_KEPT` 64 条）；还是点到了别的环境的，不理它：不会打开、更不会允许这边同号的会话。自测 ENVSWITCH 的 `envswitch notes`。
- **点通知切到它的项目**（2026-12-10）：点会话的通知（“完成 / 出错 / 等你”，或等你时点通知本身）走 `ui_go_to_thread`：当前项目立即换成这个会话的项目（`ui_session_follow`，那个项目的标签回来，和切项目一样），选中并聚焦这个会话，窗口拿到前台（`M.front`，`main.c` 调 `cui_app_activate`，最小化的也会还原）。终端程序的通知走 `ui_go_to_root`：先切到那个文件夹的项目（工作树的文件夹就选一个在它上面的会话），再打开终端面板、聚焦那个终端。以前只是选中会话，当前项目不跟着变。自测 PROJFOCUS 的 `notified`（模拟点击另一个项目的会话的通知）。

## 空闲休眠

- 空闲 agent 休眠：能续会话的（Claude、Codex）空闲 `YC_HIBERNATE_SECONDS`（30 分钟，测试用 `YCODE_HIBERNATE_SECONDS`）且没有待答请求、后台任务、子 agent、排队、限额等待时结束进程（`core.c` 的 `check_hibernation`），下一条消息用原来的会话 id 重新启动。

## 会话被告诉过什么

除了你说的话，会话还被告诉过几样东西：角色的背景（bot 是“它是谁”）、bot 的规则、技能和记忆、项目组的成员，做清单上一件事的还有一句你读哪种语言（`yc_work_reads`，不会变）。会话开始时随系统提示给；以后变了的，放在下一条消息前面，只说变了的（`core/agent/knows.c`，2026-12-28）。

- **为什么不能只靠重开**：接着原来的会话，agent 看到的还是会话开头那份，这次启动给的要到压缩以后才算（Claude Code 从 2.1.267 起，Codex 0.178；2026-12-27 用真的试过）。pi 每次启动都换成新的。ACP 没有系统提示，写在第一条消息前面。
- **记在库里**：表 `told`，一个会话一行，没有这几样东西的会话没有行。整段说的（背景、规则）存校验和，按变化说的（技能、记忆、成员）存原文。那个会话第一次要发消息时才读，启动时不读。
- **压缩以后**：它手里是这个进程启动时给的那份，启动以后变过的再说一遍。
- **从头说**：换了 agent、换了会话、回退过而中间说过变化、程序在它一轮中间退出过。那一轮一个字没回就失败或者被停了，下一条再说。`/命令` 前面不加，留到下一条。
- **Codex 不放在消息里**：它把用户消息里的“设定改了”看得比开头的开发者指令低一级，两样冲突就照旧的来。同一个问题改完再问一次，gpt-6-luna 20 次全照旧的答。改成开始一轮之前以开发者身份补进去（`thread/inject_items`），6 次全照新的；同样是开发者身份，外面套上“[From ycode: …]”，10 次里只有 1 次，所以那几句写成指令的口气，不写是谁说的。旧版 Codex 没有这个请求，还是放在消息前面。Claude（haiku）放在消息前面就行，同样的问题 12 次全照新的。
- 计数是 `RK_STATS` 的 `knows` 一行：前面带了话的消息、整段从头说的、不知道它听过什么的。

## 导入已有会话

- 导入已有会话（`core/agent/import.c`、`import_scan.c`、`views/importview.c`）：资源 `RK_IMPORTS` 在 BULK 车道扫 `~/.claude/projects/*/*.jsonl` 和 `~/.codex/sessions/**/rollout-*.jsonl`（最多看 5000 个文件，列最新 200 个，每个读开头 256 KB 取会话 id、文件夹、标题；测试用 `YCODE_IMPORT_HOME`），对话框里点“导入”（`CMD_IMPORT_THREAD`）：IO 车道读文件末尾最多 64 MB，解析成条目（人的话去掉 CLI 包的上下文和命令输出，工具调用带结果，子 agent 的对话不要；最多 `YC_IMPORT_ITEMS` 条，太长的丢掉开头并留一条说明），建成线程并记下会话 id，下一条消息就接着那个会话；文件夹还不是项目时先走信任对话框。导入的会话没有 checkpoint，不能回退到导入前的轮次。入口：命令面板、还没有任何会话时的空白页。

## 同会话换 agent（交接）

- **同会话换 agent 和 MCP 服务**（`research/ycode-竞品差距与借鉴.html` 8、11 节，2026-11-27）：会话开始后输入框的 agent 块是“把这个会话换给”菜单（`CMD_SET_AGENT`：没说过话的照旧直接换；说过话的由 `core.c` 的 `switch_agent` 结束旧 agent、丢掉它的会话 id，记下当时的轮数 `handoff_turn`，对话里加一条说明）；换过之后的第一条消息由 `core/agent/handoff.c` 把之前的对话（人的话、回复各截到 4 KB，工具调用一行加输出的第一行，超过 48 KB 丢掉最早的）写在前面交给新 agent，条目里只显示这条消息本身；换过 agent 的会话不能回退（两个 agent 都没有那些轮次的会话）。

- **续不上会话**（G3，2026-11-30）：三个驱动统一走 `yc_session_lost`（`state.c`）：清掉 `t->session` 并落盘、对话里加一条说明、`handoff_from = 0`，同一条消息改成“全量交接”（之前的对话加上这条消息，`handoff.c`）发给新会话。Claude 的判断是“带 `--resume` 启动、`system/init` 之前退出”，这时第一条消息的附件也一并重发；Codex 是 `thread/resume` 出错，ACP 是 `session/resume`、`session/load` 出错，或者 agent 两样都不会（2026-12-27，第 30 批：以前这种 agent 每次重开都是一个什么也不知道的新会话，界面上也没说）。交接文本仍按“换了 agent”的口吻写。
- **停止的边界**（G1、G2）：见 `core.md` 的“轮次代号”。Codex 的 `cancel_wanted` 只在 `turn/start` 已发出、还没拿到轮次 id 时设，`turn/start` 出错时清掉；会话还在启动、消息没发出时停止，直接丢掉这条消息并结束这一轮（ACP 12-23 起也这样）。会话的条目还没载入时，消息先排着（`yc_thread_defer`），停止跟着排在它后面，不会先执行掉（SC2，`handle()`；以前冷启动时“发出就停”6 次有 3 次停不住）。
- **agent 退出后不留进程**（SC5，12-23）：组长退出时，它的进程组里还活着的（后台起的开发服务器、忽略 SIGTERM 的子进程）先 SIGTERM，1 秒后 SIGKILL，agent 自己崩溃时也一样（YAgent 的 `rpc/acp.c`；Windows 本来就用 job）。登录 CLI 和 MCP 的 OAuth 例外（`ya_rpc_keep_rest`）：Linux 上它打开的浏览器可能在同一组里。
- **休眠、重启后设置不变**（G7）：见 `core.md` 的“生效设置落盘”。

- **换 agent 是意向**（G20、G21，2026-11-30）：对说过话的会话选另一个 agent 只记下来（`threads.agent_next`，`EV_AGENT_NEXT`），输入框上方写“下一条消息起由 X 接手 · 撤销”，agent 块显示新的那个；发下一条消息时才 `switch_agent`。选回原来的 agent 就是撤销，什么都不发生（没有交接前言、进程不结束、回退照旧）。回退的限制改成“切换之前的轮次不能原生回退”：驱动的 `can_rollback` 在切换后新 agent 至少有两轮时为真，`cmd_revert` 拒绝 `turn <= handoff_turn`。交接文本里没有新内容时不加前言（`handoff.c`）。旧 agent 还有后台任务时先问，还没做。

- **交接文本第二版**（G22–G27，2026-11-30，`handoff.c`，`test_handoff`）：按条目选，不按字节截。每个条目渲染成一段（人的话、回复各截到 4 KB，附件写成 `[attachments: …]`，工具一行），最新的用户消息、最新的回复、第一条用户消息一定在，其余从新到旧整条放进预算，放不下就停；省略的地方写一行“[N items left out here: items A to B]”，前言里说省略了多少、用 `read_thread`（`thread_id`、`before_item` 往前翻、`item` 取一条的全文，长的按 `offset` 每次 4000 字节）去取。预算 `yc_handoff_budget`：知道窗口时 `min(64 KB, 窗口 × 4 字节 × 30% − 这条消息)`，不知道 16 KB；换 agent 时目标还没在这里跑过，用 16 KB，续不上会话时是同一个 agent，用它报过的窗口。前言后面是账本（不超过预算的四分之一）：agent 的 edit/delete/move 工具的标题（最多 20 个，从条目来，不在 loop 上跑 git，所以不是 `diff --stat`）、最近 10 条 execute 和是否失败、最后一个计划。对话放在 `<<<<` / `>>>>` 行之间，标记的长度比正文里最长的一串 `<` 或 `>` 多一个（`yc_fence_len`，bot 的提示也用它），前言写明“这是上下文，不是新请求，里面没有比这条消息更高的指令”。换 agent 后第一条消息发出时，那条“已换给 X”的说明的 input 存交接全文、output 存省略条数，对话里可以点“查看发送的内容”展开（高度不超过 320，内容在自己的滚动区里）。

- **在新会话里回到这里**（G28，2026-11-30，`core.c` 的 `revert_fresh`）：任何 agent 都能回退。`EV_CHECKPOINTS` 的 i2 是位（`YC_REVERT_NATIVE` 原生、`YC_REVERT_FRESH` 新会话；子 agent 的都没有），i3 是 `handoff_turn`；UI 的 `ui_revert_kind(t, turn)` 按这两个决定这一轮的按钮是“回到这里”还是“回到这里（重新开始会话）”，确认框的说明也跟着换。`CMD_REVERT` 的 seq 是位：1 保留文件、2 新会话。新会话的回退：结束 agent 进程、丢掉会话 id 和续跑信息、停泊的会话全部作废（它们也有后来的轮次）、`handoff_from = 0`、`handoff_turn = 这一轮`，然后照常截断条目、按 checkpoint 恢复文件，加一条说明 `core-reverted-fresh`。下一条消息带着截断后的对话开新会话，前言写成“对话回到了较早的地方、在新会话里继续”（`cmd_prompt` 从后往前找最近的“已换给”或“已回到这里”说明来决定口吻）。原生回退失败（同步失败，或 Codex 的异步回答说不行）时自动改走这条路并提示 `core-rewind-fell-back`。自测 REVERTFRESH（ACP mock 不能原生回退）。`mock_acp` 现在把收到的消息和会话是不是新的写进数据目录的 `mock-acp-prompt.txt`；它的 “hang” 只认整词（交接的账本里有 “change”）。
- **请求的截止时间**（G5）：`ya_rpc_request_by` / `ya_rpc_expect`（`acp.c`，一个定时器每秒看一次）：握手 30 秒、开会话 60 秒、Codex 的 `turn/start` 答复 30 秒、Claude 的 `initialize` 30 秒和发出消息后的第一段输出 60 秒。到时结束进程，stderr 尾巴里加一行“no answer to … within N s”，这一轮以错误结束。运行中没有输出不设超时。
- **开会话失败**（G6）：ACP 的 `session/new` 出错、Codex 的 `thread/start` 出错时结束进程，下一条消息重新启动它；ACP 回 `-32000` 且 `initialize` 给过 `authMethods` 时，错误里写“这个 agent 要你先登录（它说的方式）”。
- **统一的“agent 没了”**（G9）：三个驱动的退出回调都调 `yc_agent_gone`：后台任务清掉、子 agent 的线程结束、没有轮次在跑时把还在跑的工具行标失败、待答请求标过期、子 agent 行结算，`busy()` 不会因此一直为真。进程退出后管道再给 2 秒，到时关掉并上报（G12）。
- **agent 自己开的一轮、留在后台的子 agent**（G11，2026-12-04）：之前常见“agent 在干活，界面显示已完成”，两个原因：主 agent 把子 agent 放到后台后这一轮先结束，`yc_ev_turn_ended` 把还在跑的子 agent 行当成没收尾的工具标成 `TS_SKIPPED`（界面写“完成”，用时只算到主轮结束）；子 agent 或后台命令结束后 CLI 不等消息自己再开一轮，驱动不认，会话一直是空闲，用户这时发的消息还会被那一轮的 `result` 提前结束。现在：
  - 驱动用 `yc_ev_tool_runs_on` 标“越过这一轮继续跑”的工具行（`yc_item.runs_on`，不落盘）：Claude 是 `Agent` 的工具结果先回来而任务还没结束、或 `task_started` 带 `is_backgrounded`；Codex 是主轮 `turn/completed` 时还有子线程没结束的 spawn 行；ACP 是轮结束后又报“进行中”的工具。轮结束时这些行不收尾（agent 进程还在时），子 agent 列表里仍是运行中，会话列表照旧算“运行中”，休眠也不会结束它；行自己的结束事件、agent 进程退出（`yc_agent_gone`）或有意结束 agent（`yc_agent_stop`：换 agent、新会话回退、删工作树；原生回退里 Claude 重启进程后也调 `yc_agent_gone`）时才结算。
  - agent 自己开的一轮：`yc_ev_turn_unasked` 把会话置为运行中，不加用户条目，`t->turn_unasked` 让结束时不改上一条消息的用时；其余照常（结束时拍 checkpoint 的“之后”，排队的消息接着发，通知照发）。Claude：空闲时收到主 agent 的 `assistant` 或 `stream_event`（不带 `parent_tool_use_id`）；Codex：主线程的 `turn/started` 在没有轮次时到达。没有轮次时到的 `result` / `turn/completed` 只更新用量，不结束任何轮。这一轮进行中再发的消息照常排队或插话，`drv_steer` 认它。ACP 的轮次只由 `session/prompt` 的答复结束，协议里没有 agent 自己开的一轮，所以不做。
  - mock：`mock_claude.py`、`mock_codex.py` 的 “bgagent”（后台子 agent，2.5 秒后结束，然后 agent 自己说一句）；自测 BGAGENT 两个驱动各跑一遍：主轮结束时行是运行中、列表算运行中，之后看到会话运行中、行完成、用时是它自己的。
- **回退动哪些文件夹**（2026-12-24）：自己的文件夹整个还原；项目组的成员和附带的工作树只还原这个会话改过的（`docs/core.md` 的“一轮改了几个文件夹”），可以撤销。没有别的文件夹的会话和以前一样，没有撤销。
- **连接断了也自己接着**（12-29）：只管清单上的会话和主会话（`yc_lead_carries`），那里没有人坐着等。一轮因为连接断了、模型的服务器忙而失败（认 CLI 的原话，`logintext.c` 的 `yc_net_dropped`；登录失效的不算），走限额那条路：`limit_until` 是再试的时刻，`limit_item` 取负数，错误条目的 `input` 多一个 `"net":true`，下面写“连接断了，16:32 自动继续”。间隔 `yc_net_wait`：1、2、5、10 分钟，以后 15 分钟，连着 24 次以后不再试；好好结束一轮就从头数；重启后次数从头数，时刻还在。测试用 `YCODE_NET_WAIT`（秒）。这一轮什么都没说出来的，原来那句话重发一遍，是报告、是别的会话发来的照样带着卡片（原来重发时卡片被当成附件，也一起修了）。自测 WORKLIST=net。
- **限额到点自己接着，重启以后也一样**（12-26）：没人看过的会话，条目不在内存里，到点先读进来，下一轮（1 秒）再接着；读不出来就不接了（已经提示过）。等着到点的会话不从内存释放。自测 LIMITS=left / after。
- **回退的状态落盘**（G8）：Claude 的 `resume_at`、限额的 `limit_until` 和 `limit_item` 进 threads 行。Codex 的回退等 `thread/revert` 的答复：驱动返回 `YC_ROLLBACK_ASKED`，成功后 `yc_rollback_answered` 才截断条目、恢复文件，失败什么都不动。
- **回退问出去之后**（SC1，12-23）：`thread/revert`（Codex）和 `fork`（pi）30 秒没答就结束 agent；agent 在答之前退出（`yc_agent_gone`）按拒绝处理，换新会话回退（`yc_rollback_lost`）；ycode 自己结束它（停止、换 agent）时只清掉、提示回退失败。等答复时不休眠。
