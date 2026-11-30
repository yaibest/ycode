# ycode 给 agent 的 MCP 服务

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## MCP 服务

- MCP 服务（`core/mcp/`）：core 在 127.0.0.1 的随机端口上开一个 Streamable HTTP 的 MCP 服务（只回 JSON，GET 回 405），每个 agent 启动时拿到自己线程的随机令牌（`uv_random`，令牌就是身份：只能看、只能开同一个项目的会话）：Claude 用 `--mcp-config` 指向数据目录 `mcp/` 下 0600 的文件（令牌不出现在进程列表里），另设 `MCP_TOOL_TIMEOUT`；Codex 用 `-c mcp_servers.ycode.url=…`、`bearer_token_env_var`（令牌在环境变量里）、`tool_timeout_sec`。四个工具：`list_threads`、`read_thread`（`handoff.c` 的文字）、`start_thread`（默认新工作树；这样开出来的会话不能再开，每个会话最多开 `MCP_STARTS` 个）、`wait_thread`（答复挂起到那个会话这一轮结束，`yc_mcp_turn_ended`，不让 agent 轮询；最长 1 小时）。agent 调用这些工具和别的工具一样要你批准：Claude 走 `can_use_tool`，Codex 走 `mcpServer/elicitation/request`（`drv_codex.c` 的 `on_elicitation`，答复是 `{action, content}`，表单按默认值填）。设置“允许 agent 使用其他会话”（`PREF_AGENT_TOOLS`，`agents.ycodeTools`，agent 下次启动时生效）。ACP agent 还没有接（`session/new` 的 `mcpServers`）。自测 `YCODE_SELFTEST_MCP`（mock_claude 真的发 HTTP 请求），真实 agent 用 `YCODE_SELFTEST_MCP_REAL=claude-code` / `codex-cli`（各花一轮，2026-11-27 两个都实测通过）。

- **关系落盘、权限封顶**（G40、G45，2026-11-30）：令牌存在 `yc_thread.mcp_tok` 里（不再有 256 个的表）；`threads.origin` 记发起它的会话，“被启动的不能再启动”和“最多启动 8 个”都从这一列算，重启后照旧。`start_thread` 多了 `mode` 参数；新会话的权限模式继承发起者当前的（`config_json`，没有就看 `want_config`），并以它为上限：要求更宽的直接拒绝；目标 agent 上次报告过的模式里取不超过上限的最宽一档（按 `mode_rank`：plan < 问 < 自动改文件 < 全部放行），不知道它有什么模式时同一个 agent 就用发起者的值，否则让它按自己的默认启动。agent 之间不能互相批准请求。

## 完成时唤醒、短等待、报告（G41–G43、G48，2026-11-30）

- **报告**（G43，`mcp.c` 的 `report`）：会话 N（标题、agent）这一轮怎么结束的（完成、出错、被人停止、在等人批准）、工作树路径和分支、这一轮 edit 类工具的标题（最多 20 个，从条目来；改动的 +/- 由 git 任务稍后算，不等它）、最后一段回复（超过 8 KB 截断并说明用 `read_thread` 取全文）。工作树里的任务末尾由 ycode 附一句“做完请提交到这个工作树的分支”。“未提交的改动”“领先基线几个提交”要跑 git，不在 loop 上算，报告里没有。
- **唤醒**（G41）：子会话一轮结束（`yc_mcp_turn_ended`）时，有人挂着 `wait_thread` 等它就照旧答复；没有的话，报告放进发起者的队列（`core.c` 的 `yc_queue_report`），开头写明“这是 ycode 的报告，不是人的话”。还没发出去的报告会接着并入后来的（最多 8 条、32 KB，bot 的“连着几条合成一轮”也用这个）。发起者空闲且队列没被暂停就立即开一轮；人停掉过发起者（队列暂停）时报告留着，等人下次发消息。发出的用户条目 `title = "report"`，对话里在它上方写“来自 ycode：这个会话启动的会话的报告”。`start_thread` 的 `notify: false` 不报告（只在内存里，重启后恢复成报告）。重启后队列里的报告变成普通的排队消息（不再合并）。
- **等待缩短**（G42）：`wait_thread` 默认 30 秒、最长 45 秒；超时的答复写明“它完成时会唤醒你，不要再等也不要轮询”。子会话在等人批准时立即返回并说明。工具说明同步改了：`start_thread` 说报告会作为消息到来，不用等。
- G48：等待里“队列有消息”只在队列没暂停时算在工作。
- 自测 REPORT（mock-claude 的 “start one and go” 起一个会话就结束这一轮，子会话完成后父会话自动开第二轮回复 “Got the report.”）；MCP 场景的 mock 在“等人批准”时再等一次。

## 停止和删除传递、同时运行的上限（G44、G46，2026-11-30）

- `EV_THREAD` 的 `base` 是发起它的会话（`origin`），UI 存在 `ui_thread.origin`。
- **停止**（G44）：输入框的停止按钮走 `ui_stop_thread`：它启动的会话里还有在运行的，先弹确认框列出它们（`ui_started_list`，超过几行在自己的滚动区里），“一起停止”默认勾上；没有就直接停。删除会话的对话框里同样列出、默认一起停止。子会话被人单独停止时，发起者收到的报告写“被人停止”（G43 的报告）。自测 STOPKIDS（子会话卡在没人答的权限请求上）。
- **同时运行的上限**（G46）：设置 `agents.startedAtOnce`（Agents 页，默认 6，1–32）。agent 启动的会话（`origin > 0`）要开一轮时，如果正在运行的 agent 已经有这么多，消息放进它自己队列的最前面并标 `cap_wait`，任何一轮结束时重新看一次。人自己发的消息不受限。重启后 `cap_wait` 不保留，消息留在队列里（重启后队列是暂停的）。自测 REPORT=cap（上限 1，mock-claude 的 “start one and go slowly” 让父会话多跑 2 秒，子会话在这期间排队）。

## ACP 的 agent（F6，2026-12-01）

- `drv_acp.c` 在 `session/new`（以及 resume、load）的 `mcpServers` 里放 ycode 的服务：`{type: "http", name: "ycode", url: "http://127.0.0.1:<端口>/mcp", headers: [{name: "Authorization", value: "Bearer <这个会话的令牌>"}]}`。只给在 `initialize` 里声明了 `agentCapabilities.mcpCapabilities.http` 的 agent，没声明的照旧发空数组；设置 `agents.ycodeTools` 关掉时也不发。
- mock ACP agent 声明了 HTTP，消息里有 “ycode tools” 时对给它的每个服务发 `initialize` 和 `tools/list`，把工具名当回答。自测 ACPMCP：回答里有 `read_thread`。
