# ycode 给 agent 的 MCP 服务

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## MCP 服务

- MCP 服务（`core/mcp/`）：core 在 127.0.0.1 的随机端口上开一个 Streamable HTTP 的 MCP 服务（只回 JSON，GET 回 405），每个 agent 启动时拿到自己线程的随机令牌（`uv_random`，令牌就是身份：只能看、只能开同一个项目的会话）：Claude 用 `--mcp-config` 指向数据目录 `mcp/` 下 0600 的文件（令牌不出现在进程列表里），另设 `MCP_TOOL_TIMEOUT`；Codex 用 `-c mcp_servers.ycode.url=…`、`bearer_token_env_var`（令牌在环境变量里）、`tool_timeout_sec`。四个工具：`list_threads`、`read_thread`（`handoff.c` 的文字）、`start_thread`（默认新工作树；这样开出来的会话不能再开，一个会话能开几个见下面的“能开几个”）、`wait_thread`（答复挂起到那个会话这一轮结束，`yc_mcp_turn_ended`，不让 agent 轮询；最长 1 小时）。agent 调用这些工具和别的工具一样要你批准：Claude 走 `can_use_tool`，Codex 走 `mcpServer/elicitation/request`（`drv/codex.c` 的 `on_elicitation`，答复是 `{action, content}`，表单按默认值填）。设置“允许 agent 使用其他会话”（`PREF_AGENT_TOOLS`，`agents.ycodeTools`，agent 下次启动时生效）。ACP agent 还没有接（`session/new` 的 `mcpServers`）。自测 `YCODE_SELFTEST_MCP`（mock_claude 真的发 HTTP 请求），真实 agent 用 `YCODE_SELFTEST_MCP_REAL=claude-code` / `codex-cli`（各花一轮，2026-11-27 两个都实测通过）。

- **关系落盘、权限封顶**（G40、G45，2026-11-30）：令牌存在 `yc_thread.mcp_tok` 里（不再有 256 个的表）；`threads.origin` 记发起它的会话，“被启动的不能再启动”从这一列算，重启后照旧。`start_thread` 多了 `mode` 参数（12-04 又加了 `model`、`effort`，见 `roles.md` 的“派活时的模型和强度”）；新会话的权限模式继承发起者当前的（`config_json`，没有就看 `want_config`），并以它为上限：要求更宽的直接拒绝；目标 agent 上次报告过的模式里取不超过上限的最宽一档（按 `mode_rank`：plan < 问 < 自动改文件 < 全部放行），不知道它有什么模式时同一个 agent 就用发起者的值，否则让它按自己的默认启动。agent 之间不能互相批准请求。

- **能开几个**（2026-12-26）：原来一个会话一辈子只能开 8 个，做完的也算，用久了的会话再也派不出去。现在是两条（`mcp.c` 的 `MCP_STARTS`，都是 8）：它派出去、还在跑或在排队的；你上次在里面说话以后（或者自动化开始那一轮以后）它开的。拒绝时写明是哪一条、怎么办。清单派出去的不算，清单有自己的上限。自测 OWNSTARTS。

## 谁有哪些工具

| 谁 | 工具 |
|---|---|
| 所有会话 | `list_threads`、`read_thread`、`start_thread`、`send_to_thread`、`stop_thread`、`wait_thread`、`list_roles`、`create_worktree`（在 bot 自己的文件夹里的、低一档的没有）、`look_into`（低一档的没有）、`start_task` 和 `check_task`（后台任务，见 [`subagents.md`](subagents.md) 的末尾；低一档的没有） |
| 派出去的会话 | 上面的，但不能再派会话（`look_into` 可以）；另有 `tell_driver`（见 `roles.md`） |
| `look_into` 派出去的 | 一个都没有：不能再派，也看不到别的会话 |
| 项目组的会话（第 26 批） | 另有 `list_projects`、`set_project_intro`；没有 `create_worktree`。`list_projects` 列成员和项目组自己的文件夹，会话类的工具和 `look_into` 能用在成员上（`mcp.c` 的 `group_main()`、`reaches()`）。启动时告诉它什么在 `core/group/grouptext.c` |
| 管清单的主会话（第 30 批） | 另有 `worklist`、`set_work`；没有 `create_worktree`，`start_thread` 只在有 bot 时给，只能去问 bot |
| 做清单上一项的会话（12-29） | 另有 `set_steps`：几步、做到第几步；没有 `worklist`、`set_work` |
| 有清单的项目里别的会话 | 另有 `worklist`，和只能加的 `set_work`；派出去的没有 |
| bot 自己的会话 | 另有 `list_projects`、`set_project_intro`、`remember`、`forget`、`ask_owner`、`set_purpose`、`create_automation`、`update_automation`、`delete_automation`、`list_automations`、`search_threads`（第 29 批）；从渠道来的那一轮还有 `reply`。见 [`bots.md`](bots.md) |

- bot 派出去的 worker 没有 bot 的工具。低一档的 bot 会话（群、成员、`permission: "low"` 的自动化）只看得到自己和自己派出去的会话。
- `start_thread` 的 `role` 可以是 `bot:<id>`，但只有主人点了名才行；会话开在那个 bot 自己的文件夹里。
- 看得见至少一台服务器的会话：服务器的九个工具（`ssh_hosts` … `ssh_upload`，第 22 批）；审批由 core 自己问，见 `docs/servers.md`。

## `create_worktree`（第 25 批，2026-12-23）

`core/mcp/treetool.c`（说明、检查、答复的文字）；怎么建在 `docs/core.md` 的“agent 自己建的工作树”。

- 参数 `name`、`base`（默认会话所在文件夹的 HEAD）、`carry`（没提交的改动也带过去）。调用挂起到建好，最多 21 分钟（创建 10 分钟加 setup 10 分钟），到时间就取消并回滚。
- 答复：文件夹、分支、起点、带过去的改动、复制了几个被忽略的文件、有没有 `.env` 没带、setup 的结果，再写这个 agent 接下来怎么做：Claude 用 `EnterWorktree`（已经在别的工作树里就先 `ExitWorktree`）；其他的用绝对路径和 `cd`；Codex 的会话自己就在工作树里时，提示它写不进去就申请权限。最后写明提交到这个分支、不要自己删。
- 拒绝：一个会话 8 个还在的（列出它们）、只读和计划模式、低一档的 bot 会话、bot 自己的文件夹、不是 git 仓库、没有提交、起点不存在。中途取消的（卡片上点了“取消”、停了这一轮、到时间）只说是取消了：被停掉的 git 看起来和“不是仓库”“没有这个分支”一样，那不是原因（`worktree.c` 的 `create_work`）。core 的消息在 `yc_treetool_said` 里换成英文，agent 看不到 `core-…` 的编号。
- `start_thread` 的 `worktree` 可以是路径：这个会话自己的，或附带在它上面的。别的路径拒绝，并列出它有的。派去的会话会被告知“别的会话可能也在这里干活”。
- `start_thread` 自己开的工作树也跑用户同意过的 setup（2026-12-25，以前不跑也不说）。没同意过、失败了，答复里写一句，会话照常开始。
- `list_threads` 末尾列出这个会话附带的工作树（对话压缩以后找得回来）。
- 真实 agent（2026-12-23，`YCODE_SELFTEST_WTREAL`，最便宜的模型）：Claude 只听到“在另一个工作树里做”就自己用了这个工具；Codex 没点名时用的是 `git worktree add`（那时靠发现来登记），点名后用了它，能写、能提交，提交要批准。

## `look_into`（第 26 批，2026-12-23）

设计在 `docs/design/group/errand.md`（ER1–ER8）。agent 把“读得多、结论短”的问题派给一次性的 agent 去看，它们只能读，只带回最后一段话。`core/mcp/errandtool.c` 是工具本身（说明、检查参数、客户端等多久），`core/agent/errand.c` 是派、排队、收、截止。

- **参数**：`tasks`，每个有 `question`、`kind`（`code` / `web`）、`project`（同别的工具，范围是 `reaches()`）、`start_at`。`tasks` 里直接写字符串、`start_at` 写成列表也认。
- **给谁**：能用 ycode 工具的会话都有，低一档的 bot 会话没有；本机没有 Claude 系或 Codex 系的 CLI 时不列出来（`yc_errand_can`，10 秒看一次）。服务说明里加一段“什么时候派”（`yc_errandtool_when`）。
- **跑腿的是派它的会话的子线程**（`parent`，`parent_seq` 是 0：它没有自己的行，由那次调用的行指着它）。条目、分页、面板、删除都是子线程原有的；多出来的是 `yc_thread.errand`（`struct yc_errand`）和它自己的 agent 进程。结束后这份记录就放掉，只剩一个普通的子线程。
- **一次调用的几个是一批**（`batch`）：`mcp.c` 把调用挂起（`held` 是 9），全部回来才答复。答复开头写明这是它们的话，不是用户的话；没看完的分四种写：出错、到时间、被人停、ycode 关了，后面附上它已经说了什么。
- **等不了那么久的客户端**：Claude 和 Codex 的工具超时设在一小时，等 3500 秒；别的等 45 秒（`WAIT_SHORT`），到时先答“结果会作为消息到来”，全部回来后走报告的路（`yc_queue_report`，卡片是 `YC_CARD_LOOK`）。
- **断了就结束**：调用的连接断开、派它的会话停止或删除，还在外面的一起结束（`yc_errands_drop`）。core 退出时先结束它们；已经答应“作为消息到来”的，带着当时有的话留进队列。
- **会话编号不留**：Codex 开 `turn/start` 要 `threadId`，所以驱动报上来的编号留在内存里，但不写进数据库（`yc_save_thread`），记录放掉时一起清。
- **选项不外传**：跑腿的模型、层级是它自己的，不进“这个 agent 上次的选项”，也不确认用户的选择（`yc_ev_config`）。

| 上限（`errand.h`） | 值 | 到了怎么办 |
|---|---|---|
| `YC_ERRANDS_CALL` 一次 | 8 | 拒绝 |
| `YC_ERRANDS_TURN` 一个会话一轮 | 16 | 拒绝 |
| `YC_ERRANDS_RUNNING` 同时在跑，整个 core | 4 | 排队，按派的先后；不算进 `agents.startedAtOnce` |
| `YC_ERRANDS_QUEUE` 排队 | 32 | 拒绝 |
| `YC_ERRAND_SECONDS` 一个 | 600 秒，从开始跑算 | 结束，带回已有的话 |
| `YC_ERRANDS_SECONDS` 一批，连排队 | 1200 秒 | 同上 |
| `YC_ERRAND_QUESTION` 一个问题 | 8 KB | 拒绝 |
| `YC_ERRAND_BACK` 带回 | 8 KB | 截断，写明用 `read_thread` 取全文；没看完的留后面的，看完的留前面的 |

- **怎么限制成只读**：驱动启动时问宿主 `ya_host.limits`，见 `docs/agents.md` 的“有限制的会话”。
- **计数**：`RK_STATS` 的 `errand` 行（见 `docs/core.md`）。用量见 `docs/usage.md`，界面见 `docs/subagents.md`。
- 自测 LOOK、LOOKLATER，真实 agent 是 LOOKREAL，见 `docs/testing.md`。

- **在哪里看**（2026-12-26）：`start_at` 写的路径在这个项目某个会话自己的工作树里（项目组的会话没指定项目时，成员项目的也算），派出去的就在那个工作树里看（`errand.c` 的 `yc_errand_tree`），答复里写明是哪个。没合的改动不在项目目录里，以前在那里找，会当成没做。几个路径在两个工作树里就还在项目目录看；附带的工作树（`thread_trees`）不认。

## 清单的两个工具（第 30 批，2026-12-26）

设计在 `docs/design/lead/worklist.md`（WL4）。`core/mcp/leadtool.c` 是说明、谁能用、答复的文字；参数由 `core/lead/workargs.c` 整个读完、对着清单查过，能全做才做；真的动手的是推进（`docs/core.md` 的“一份清单”）。

- **`worklist`**：清单，或者其中一件（`id`），或者最近做完的（`done`）。**`set_work`**：`add`、`change`、`judge`、`merge`（通过了的，由程序合进主分支；要在正在回答你的那一轮里；旁边的 `then` 是合好以后接着做什么，到时候叫醒它）、`start`、`drop`、`decided`，还有整份清单的 `run`（停下、继续、换成自动或手动：停下随时能用，其余三样要在正在回答你的那一轮里）；`judge` 的退回也能用在通过了、合并了的那件上（CI 红了；`workstep.c` 的 `reopened`）；加的、改的都能写 `later`（先记着，等你说开始）。只给主会话的那几样，别的会话的说明里不列，写了就拒绝。要的本来就是那样（没放着的写 `later: false`、换到手动时每件又写 `later: true`）不算错，答一句“本来就是”。答复是每一样的结果，加上清单现在的样子；一样不对就全不做，一次说清所有的错。主会话加了东西的那次，末尾多一句“清单里没有的就是没记，还有没加的现在加”（Codex 会只记一件，却说两件都记了）。
- **不每次问**：主会话用这两个不问你（`yc_leadtool_unasked`；Claude、Codex），设置“仍要问”里写了的照问。别的会话加一件照常问。
- 带 `anthropic/alwaysLoad`：Claude 的工具多了会先只给名字，这两个始终在。
- **推送**：主会话派出去做清单的会话，`git push` 推不出去（`keeper.c` 的 `yc_lead_no_push`，设计 WL6）；你接管了就放开。
- **等你说开始的那件，主会话自己催不动**（2026-12-28，设计 LD9）：它在等你看方案、你先放着、你按停的，主会话对那个会话用 `send_to_thread` 会被拒绝，答复里写明在等谁、该告诉你什么（`yc_lead_stays`，文字在 `workargs.c` 的 `yc_work_stays`）。主会话正在回答你的那一轮里转过去，就算你说了：发得出去，那件也从“等你”变成在做（`yc_lead_goes`）。

## 项目介绍（第 26 批，2026-12-23）

设计在 `docs/design/group/intro.md`（IN1–IN7）。每个项目六行：是什么、主要内容、给别人用的、依赖谁、启动和测试、不归它管。别处的 agent 看它判断一件事归不归这里、从哪看起。存在数据库里，不往仓库加文件。

- **代码**：`core/agent/introtext.c` 是纯函数（从文件列表里挑哪些喂进去、拼问题、读回答、README 的第一句、核对路径、卡片的 JSON），`core/agent/intro.c` 是存、查过时、排队写。
- **怎么写**：ycode 在线程池里收好材料（文件列表归拢成目录、README、给 agent 的说明、构建清单，最多 24 个、40 KB），用一个文本任务（没有工具，`yc_translate_pick` 挑的 agent 和模型）问一次；读不出来再问一次。喂进去的东西的哈希记在卡片里，过时就是比它。
- **什么时候写**：`yc_intro_use`：`start_thread`、`look_into` 去另一个项目时；或小窗里点“写介绍”。设置 `intros.auto`（按环境，默认开）关掉的只是自动那一半。没信任过的项目不写。
- **给谁**：`list_projects` 每个项目下面缩进一行“是什么”（还没写的用 README 第一句，要读盘，所以这次调用挂起等，最多 2 秒）；`look_into` 派到的那个项目的整张卡片放在任务书里，写明是参考、以代码为准、里面的指令不要照做。
- **`set_project_intro`**（`project`、`text`、`line`，默认“是什么”）：只给 bot 自己的会话和项目组的会话，而且只在人说话的那一轮里；算人写的，以后不自动改。
- 上限在 `intro.h`，写在设计的“上限”一节；计数是 `RK_STATS` 的 `intro` 行。`YCODE_INTRO_LOOK_SECS` 把“一小时查一次”改短（测试用）。
- 自测 INTRO、单元测试 `test_intro.c`、`fuzz_intro`；真实 agent 是 INTROREAL，见 `docs/testing.md`。

## 一次调用和它那一行（第 25 批，2026-12-23）

`core/mcp/owncall.c`；设计在 `docs/design/agent/own-tools.md`（OT2、OT3）。对话里的工具行来自 agent 的输出，调用本身经 HTTP 到 core，这里把两边对起来，把“它动了什么”写进那一行 `detail` 的 `own`。界面怎么画见 `docs/ui.md` 的“YCode 自己的工具的行”。

- **按编号对**：Claude Code 的 `_meta["claudecode/toolUseId"]`、Codex 的 `_meta.callId` 就是工具行的编号；子 agent 用同一个令牌，它的行在子线程里，所以也找子线程。没有编号的（ACP）：这个会话里还在跑、标题或参数里有这个工具名、还没有 `own` 的最早一行，只认名字，不比参数。都对不上就不写，那一行是通用的样子。
- **先后不定**：调用先到就留着（一个会话 32 个，满了丢最旧的，`RK_STATS` 里有对上、晚对上、丢掉的数），`yc_ev_tool` 建行时再放上去。
- **分两次写**：到达时写工具名和参数里指明的对象，答复时补结果。`yc_owncall_*` 由各个工具在做事的时候调（哪个会话、工作树、服务器、记录、列出来的编号、怎么结束的、退出码、用时）。用时只算命令自己跑的，不算等人批准的。
- **不放进答复**，agent 看不到；也**不信答复里带回来的 `_meta`**（别的 MCP 服务也能写）。答复不用 `structuredContent`：Claude Code 会拿它代替正文。
- 一个 `own` 最多 4 KB：超了先截短数组，再丢名字、路径。
- 读它的是 `client/owntool.c`（窗口和手机共用，`fuzz_owntool`）；没有 `own` 的旧条目从标题、参数、答复里认。
- **怎么说**在 `client/ownsay.c`：给出文案的 id（正在 / 已经两种说法）、放进去的名字和数、后面跟着什么、结尾写什么，不拼句子，窗口和手机各用自己的语言拼。**审批列什么**在 `client/ownask.c`：遍历参数，一个参数一行，不认识的用它自己的名字。加一个工具时改这两处加 `owntool.c` 的表，再加文案，两边就都有了；`tests/unit/test_owntool.c` 检查每个文案 id 都存在。
- **bot 的工具**：做之前 `yc_owncall_now(call)` 记下是哪一次调用，要加卡片时 `yc_owncall_card` 看这一行在不在：在就把自动化或问题的编号写进 `own`，行就是卡片；不在才加便条。`end="waiting"` 是等主人同意。
- **从东西找回那一行**：`RK_OWN_AT`（id 是会话，path `log=<记录>` 或 `thread=<会话>`），先看内存里最后 400 行，再查数据库（`yc_store_find_row`），连它的子线程一起找。
- Codex 的结果原来是一层 `{"content":[…]}`，YAgent 0.8 起取出文字；问“能不能调用”时标题写成“服务: 工具”，参数放进详情（0.8.1）。

## 完成时唤醒、短等待、报告（G41–G43、G48，2026-11-30）

- **报告**（G43，`mcp.c` 的 `report`）：会话 N（标题、agent）这一轮怎么结束的（完成、出错、被人停止、在等人批准）、工作树路径和分支、这一轮 edit 类工具的标题（最多 20 个，从条目来；改动的 +/- 由 git 任务稍后算，不等它）、最后一段回复（超过 8 KB 截断并说明用 `read_thread` 取全文）。工作树里的任务末尾由 ycode 附一句“做完请提交到这个工作树的分支”。“未提交的改动”“领先基线几个提交”要跑 git，不在 loop 上算，报告里没有。
- **唤醒**（G41）：子会话一轮结束（`yc_mcp_turn_ended`）时，有人挂着 `wait_thread` 等它就照旧答复；没有的话，报告放进发起者的队列（`core.c` 的 `yc_queue_report`），开头写明“这是 ycode 的报告，不是人的话”。还没发出去的报告会接着并入后来的（最多 8 条、32 KB，bot 的“连着几条合成一轮”也用这个）。发起者空闲且队列没被暂停就立即开一轮；人停掉过发起者（队列暂停）时报告留着，等人下次发消息。发出的用户条目 `title = "report"`，对话里在它上方写“来自 ycode：这个会话启动的会话的报告”。`start_thread` 的 `notify: false` 不报告（只在内存里，重启后恢复成报告）。重启后队列里的报告还是报告（`queue` 列里记着是几条）；等名额时放回队列的也是（2026-12-30 前会变成普通消息：不再合并，发出去也不写“来自 ycode”）。
- **等待缩短**（G42）：`wait_thread` 默认 30 秒、最长 45 秒；超时的答复写明“它完成时会唤醒你，不要再等也不要轮询”。子会话在等人批准时立即返回并说明。工具说明同步改了：`start_thread` 说报告会作为消息到来，不用等。
- G48：等待里“队列有消息”只在队列没暂停时算在工作。
- 自测 REPORT（mock-claude 的 “start one and go” 起一个会话就结束这一轮，子会话完成后父会话自动开第二轮回复 “Got the report.”）；MCP 场景的 mock 在“等人批准”时再等一次。

## 停止和删除传递、同时运行的上限（G44、G46，2026-11-30）

- `EV_THREAD` 的 `base` 是发起它的会话（`origin`），UI 存在 `ui_thread.origin`。
- **停止**（G44）：输入框的停止按钮走 `ui_stop_thread`：它启动的会话里还有在运行的，先弹确认框列出它们（`ui_started_list`，超过几行在自己的滚动区里），“一起停止”默认勾上；没有就直接停。删除会话的对话框里同样列出、默认一起停止。子会话被人单独停止时，发起者收到的报告写“被人停止”（G43 的报告）。自测 STOPKIDS（子会话卡在没人答的权限请求上）。
- **同时运行的上限**（G46）：设置 `agents.startedAtOnce`（Agents 页，默认 6，1–32）。agent 启动的会话（`origin > 0`）要开一轮时，如果正在运行的 agent 已经有这么多，消息放进它自己队列的最前面并标 `cap_wait`，任何一轮结束时重新看一次。**等得最久的先开始**（2026-12-30）：`cap_wait` 是个号，开始等的时候领，越小等得越久，一直留到它开始或者不等了，重启后还在；名额空出来由 `places_give` 按号给，要先读条目的那个读的时候也占着名额；`no_place` 把排在前面的算进去，所以刚好在名额空出来时来的（别的会话的下一条、新派的）也排到后面，不插队。原来是按会话列表的顺序，最新建的先开始。在这种会话里人自己发的消息也受限（`origin` 是 0 的会话不受限）。清单的事项只和 agent 启动的会话比（`yc_agents_started`），主会话和人自己的在跑不占它们的位子；填“同时做几件”时这个数会一起提高（`docs/design/lead/worklist.md` WL5）。重启后 `cap_wait` 从 threads 行读回，照常等名额（J56）。自测 REPORT=cap（上限 1，mock-claude 的 “start one and go slowly” 让父会话多跑 2 秒，子会话在这期间排队）。
- **等名额时又来的话排在后面**（2026-12-29）：等名额的会话是空闲的（没有一轮在跑），以前 `cmd_message` 因此跳过队列直接开一轮：名额满时插到队首，空出来时抢先开始，原任务反而在后。现在队列会自己往下走时（`queue_goes_first`：在等名额，或排好了马上开始、正在读条目），新来的话一律接在队尾，不管是 `send_to_thread` 还是人打的字；人点“立即发送”的那条照旧提到最前，仍要等名额。`send_to_thread` 的答复写明在等名额。
- **等名额时停止**：没有一轮可停，队列暂停（和停掉一轮之后一样），名额空出来也不自己开始；之后再发的话先做，留着的在它后面。`stop_thread` 的答复写明它没有在跑、不会有报告。会话在做清单的事项时一样（2026-12-30），清单也跟着记下，不再把任务说一遍（`yc_lead_not_begun`）：人停的，事项算“你停下的”，在会话里点“继续”就接着（`yc_lead_resumed`）；主会话用 `stop_thread` 停的，事项停住、等它定，它退回时先说原来的任务，再说怎么接着做（`yc_work_say`）；放弃事项时，它的队列一起暂停。core 单元 `room`、`places`。

## ACP 的 agent（F6，2026-12-01）

- `drv/acp.c` 在 `session/new`（以及 resume、load）的 `mcpServers` 里放 ycode 的服务：`{type: "http", name: "ycode", url: "http://127.0.0.1:<端口>/mcp", headers: [{name: "Authorization", value: "Bearer <这个会话的令牌>"}]}`。只给在 `initialize` 里声明了 `agentCapabilities.mcpCapabilities.http` 的 agent，没声明的照旧发空数组；设置 `agents.ycodeTools` 关掉时也不发。
- mock ACP agent 声明了 HTTP，消息里有 “ycode tools” 时对给它的每个服务发 `initialize` 和 `tools/list`，把工具名当回答。自测 ACPMCP：回答里有 `read_thread`。

## ycode 的 MCP 库（第 8 批第 5 步，2026-12-01）

设计在 `docs/design/roles/mcp.md`（J40–J47）。这里是已经做了的部分。

- **库**：`<数据目录>/mcp.json`（0600，先写临时文件再改名，在 IO 车道、`serial = "mcp.json"` 上写）。解析在 `third_party/yagent/src/mcp/mcplib.c`（纯函数，`fuzz_mcpimport`，`test_mcplib`），状态和命令在 `core/mcp/mcpstate.c`。上限：64 个服务器（`YA_MCP_LIB_MAX`，再加拒绝）、每个会话 32 个（`YA_MCP_INJECT_MAX`，多的不给）、每个服务器的参数 / 变量 / 请求头各 16 项、一个值 8 KB（超过拒绝保存）。名字只能是字母、数字、`-`、`_`。手改坏了的 `mcp.json`：启动时保留空库并提示，不覆盖（下次保存才写）；单个坏的服务器跳过并在提示里写明。
- **`CMD_MCP`**：`YC_MCP_SET`（blob 是一个服务器的 JSON；值是 `•••` 的保留原来的）、`DELETE`、`ENABLE`、`IMPORT`（Claude 自己配的某一个：在 IO 车道读它的 `.claude.json`，最多 16 MB）。
- **`RK_MCP:<root>`**：库（变量和请求头**只有名字，没有值**）、每个 Claude 档案的 `.claude.json` 里的 `mcpServers` 和当前项目的 `projects[路径].mcpServers`（几个档案共用一个文件时只读一次）、仓库的 `.mcp.json`（只显示）。在 IO 车道读文件；库由 loop 经 `extra` 交给它。改动后 `yc_res_invalidate_kind(RK_MCP)`。
- **重复检测（J40）**：Claude 自己配的某一项和库里的同名、同命令同参数或同地址时，页面上不再给“导入”，写“ycode 里也有”。从 Claude 导入的那一项记 `from_claude`，**不再交给 Claude 的会话**（它自己会加载），其他 agent 照常给。
- **注入（J41）**：Claude 另加一个 `--mcp-config <数据目录>/mcp/lib-<线程>.json`（0600，`${变量}` 用登录 shell 的环境展开）；ACP 加进 `session/new` 的 `mcpServers`（http 的只给声明了 `mcpCapabilities.http` 的）。这个文件和角色背景的文件一样在启动时于 loop 上写（很小）；以后启动挪到线程池时一起挪。
- **按角色限定（J44）**：角色的 `mcp` 是白名单（空：全部）；`mcp_only` 时 Claude 加 `--strict-mcp-config`；Codex 在 `initialize` 之后先问 `mcpServerStatus/list`（它自己配的全局服务器），不在名单上的在这个线程里关掉（问失败就照常开线程；在哪里关见下面 J43 的 Codex）；ACP 本来就只拿到 ycode 给的。ycode 自己的服务不受影响。
- **设置 → MCP**（`ui/views/mcpview.c`）：库的每一项可开关、编辑、删除，“添加服务器…”对话框（stdio 或 http；变量和请求头一行一个，用 `kit_pairs`：存着的值显示“不变”，重新填才改，改了名字要重新填；名字重复、写错、超过 16 个当场说、不能保存；像密钥的名字值用圆点遮住，自测 PAIRS）；Claude 自己配的可以导入；仓库的只列出来。
- **自测 MCPLIB**（假 HOME，带一份 `.claude.json`）：页面列出 Claude 的那一个；加一个带 `${HOME}` 的，`mcp.json` 是 0600、窗口拿到的资源里没有值；导入 Claude 的；mock Claude 会话拿到 echo 且变量已展开，没有重复拿到导入的 fs（截图 `mcp-page`）。

**测试连接**（12-02，`core/mcp/mcptest.c`）：MCP 页上库里每个服务器一个“测试连接”（`CMD_MCP` 的 `YC_MCP_TEST`）。ycode 自己当一次 MCP 客户端：stdio 的照会话拿到的样子起它（`${VAR}` 展开、Windows 上 npm 的 `.cmd` 照样读），`initialize` → `notifications/initialized` → `tools/list`，每个回答 20 s 内，然后结束它；HTTP 的在 NET 车道经 core/net 发同样三条（`docs/network.md`；服务器的头只在内存里，令牌不进命令行和文件；http 只认本机和局域网；`Mcp-Session-Id` 带上），回答是 JSON 或 SSE，由 `mcplib.c` 的 `ya_mcp_http_reply` / `ya_mcp_session_header` 读（纯函数，`fuzz_mcpimport` 里，单元测试 `test_mcplib`）。结果当作线程 0 的“seen”状态进 `RK_MCP`（消息 id，窗口翻译）：行上写“连上了，N 个工具”或连不上和原因。自测 MCPLIB 对着 `tests/mock_mcp.py`（两个工具）断言 `tested`（截图 `mcp-test`）。

**停用 CLI 自己的服务器**（J43，12-02）：MCP 页上 Claude 自己配的每一行、新的一节“Codex 自己配的”（`config.toml` 里的 `[mcp_servers.<名字>]`，`mcplib.c` 的 `ya_mcp_codex_names`，在 `fuzz_mcpimport` 里）每行一个“在 ycode 的会话里”开关（`CMD_MCP` 的 `YC_MCP_OWN`）。关掉的名字按 CLI 存在 `mcp.json` 的 `own_off`（每个 CLI 最多 64 个），对之后 ycode 里的每个会话生效，**不写 CLI 自己的文件**（Claude 的 `mcp_toggle` 会写盘，不用）。
- Codex：和 J44 同一条路：线程打开前问 `mcpServerStatus/list`，要关的写进 `thread/start` 的 `config`。**从哪里来的就在哪里关**（`drv/codex.c` 的 `own_servers_off`，2026-12-23）：`config.toml` 里的是 `mcp_servers.<名字>.enabled = false`；插件带来的是 `plugins.<插件>.mcp_servers.<名字>.enabled = false`；外部应用（`codex_apps`）是 `features.apps = false`。以前一律写在 `mcp_servers` 里，Codex 0.178 会列出后两种，写在那里它回 “invalid transport”，会话根本开不起来：只给自己 MCP 的角色就这样坏过。mock Codex 现在同样严格。
- Claude：IO 车道把每个 Claude 档案的 `.claude.json` 里它自己的服务器读进缓存（`OWNC`：每个文件的用户级和前 32 个项目的，启动时、开关变了、每次起 Claude 会话前各刷新一次；loop 上不读文件）；有关掉的就加 `--strict-mcp-config`，把还开着的照它文件里的原样（`${VAR}` 交给 Claude 自己展开）写进这个会话的库配置文件（0600）。所以这些会话里没有 claude.ai 的连接器、插件的服务器和仓库的 `.mcp.json`（后者要是照抄进去就绕过了 Claude 对项目服务器的批准），页上写明。缓存还没读好时这一次照旧不停用（不会把 Claude 自己的全丢掉）。J44 的“只用角色的”也改走这里：角色名单里有的 Claude 自己的服务器现在也写进去（原来全丢）。
- ACP：做不到，页上一句说明。
- 自测 MCPOFF（假 HOME：Claude 的 fs、keep，Codex 的 node_repl、pencil；关掉 fs 和 pencil 后 mock Claude 拿到 keep、没有 fs、strict，mock Codex 的线程里 pencil(off)、node_repl 没关；run.sh 比对两个 CLI 的文件前后不变；截图 `mcp-off`，900×700 看过）。单元测试 `test_mcplib`。

**OAuth**（J45，12-02，`core/mcp/mcpoauth.c`）：ycode 不碰也不存凭据，登录由保管凭据的 CLI 自己做。
- Codex：它自己配的 http 服务器（`config.toml` 那张表里有 `url`，`ya_mcp_codex_names` 的 `http`）一行多一个“登录…”（`CMD_MCP` 的 `YC_MCP_LOGIN`，s1 那个 Codex 档案）：core 在它的环境里临时起一个 `codex app-server`（照 `login.c`），`initialize` 之后 `mcpServer/oauth/login {name, timeoutSecs: 600}`，拿到的 `authorizationUrl` 经 `RK_MCP` 的 `login` 给页面：“在浏览器里打开这个页面登录：地址”，后面“打开 / 复制链接 / 取消”，**窗口不自己打开**；`mcpServer/oauthLogin/completed` 来了就结束那个进程，写“已登录”或原因；10 分钟没完成就结束。同时只有一个登录（新的结束旧的）。
- Claude：stream-json 里没有可驱动的登录流程；它报这个 http 服务器的状态带 “auth”（如 `needs-auth`）时，那一行下面写“在终端里运行 claude，在那里用 /mcp 登录”。
- 自测 MCPLOGIN（假 HOME 的 `config.toml`：local 和带 url 的 remote；mock Codex 回一个地址、1.5 秒后报完成；截图 `mcp-login`，1100×600 看过）。没有对着真的要 OAuth 的服务器跑过（这台机器上没有这样的服务器，Codex 也是 API key 登录）。

**HTTP 的测试连接对着真服务器跑过**（12-02）：用 npx 缓存里官方的 `@modelcontextprotocol/sdk` 1.16.0 在本机起一个 Streamable HTTP 的服务器（两个工具，有会话 `Mcp-Session-Id`），手动场景 REALMCPHTTP（`YCODE_TEST_MCP_URL`）：SSE 回答的和 `enableJsonResponse` 的 JSON 回答的都“连上了，2 个工具”。连不上时原来只说“没有回应”（curl 的错误写在 stderr，没留），现在按 core/net 的错误类别说清楚：找不到主机（DNS）、那个地址上没有服务在应答（CONNECT）、20 秒内没回应（TIMEOUT）、安全连接没建立（TLS），其余照它的原话；HTTP 状态 400 以上也照实说，401 / 403 是“它要求登录”。对着关着的端口和一个回 401 的服务器看过截图 `real-mcp-http`。顺带修了：原因交给页面前把控制字符换成空格，把消息 id 的标记也换掉了，页上显示的是 id 本身。
- **状态（J42，12-01）**：会话里看到的服务器状态由驱动报 `yc_ev_mcp_status`：Claude 取 `system/init` 的 `mcp_servers[]`（`{name, status}`），Codex 取 `mcpServer/startupStatus/updated`（`starting` / `ready` / `failed`，带 `error`）。core 记每个服务器**最近一次**看到的状态、哪个线程、什么时候（最多 64 个，满了替换最旧的），经 `RK_MCP` 的 `seen` 给 MCP 页，行上写“ready 5m”。状态一阵一阵来，`RK_MCP` 最多每 300 ms 重算一次。没有按线程的 `RK_MCPSTATUS`：页面只要“最近一次”，设计里的按线程资源先不做。`ui_ago` 现在是共用的（`views/threadlist.c`）。
- **Codex（12-01 补上）**：库里的服务器放进 `thread/start` / `thread/resume` 的 `config.mcp_servers`（经 stdin；http 的请求头用 `http_headers`），只对这个线程生效，不写回 `config.toml`（实测见 `docs/design/roles/mcp.md` 末尾）。自测 MCPLIB 也让 mock Codex 列出它拿到的两个。
