# agent：驱动、配置项、“/”命令、标题栏状态

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 驱动接口和配置项

- **agent 接入通过驱动接口**（`core_internal.h` 里的 `yc_driver`）。驱动只通过 `yc_ev_*` 报告事件，不直接操作 item；配置项统一用 ACP 的 `configOptions` 形状，按 `category` 分：`mode`、`model`、`thought_level`（思考强度）是 ACP 的，`_speed`（速度档）是 ycode 自己的；只报告这次会话真的有的（按当前模型：Claude 取 `initialize` 的 `models[].supportedEffortLevels`，当前值用 `get_settings` 的 `applied.effort`，改用 `apply_flag_settings {effortLevel}`，立即生效；Codex 取 `model/list` 的 `supportedReasoningEfforts` 和 `serviceTiers`，当前值先用 `thread/start` 回复里的 `reasoningEffort` / `serviceTier`，选了就在每次 `turn/start` 带上 `effort` / `serviceTier`，`"default"` 是标准速度）；强度的名字用 `yc_effort_name`。输入框底部一行是紧凑的选择块（kit 的 `kit_chip`：标志、文字、小箭头，左右各 6）：agent 是“标志 + 名字”一块（会话开始后只显示），模式等各一块，模型和思考强度是连成一体的两块（`KIT_CHIP_LEFT` / `_RIGHT`，平时和别的块一样没有外框，中间一道细线，各自悬停、各开各的菜单：“GPT-6-Sol | 中”），速度是一个闪电开关，提示里是 agent 自己对它的说明（“2x speed, increased usage”）；这些菜单带动画（`kit_menu_opts.motion`，CUI 的 `cui_popover_opts.motion`，其余菜单仍是 Winc 的无动画）。模型有 `MODEL_SEARCH_AT`（7）个以上时菜单顶部有搜索框（名字或值，不分大小写），列表最多 `MODEL_ROWS`（10）行高、超出滚动，打开时滚到当前那个。还没有会话的线程（重启后的老会话）、草稿、选了“换给 X”还没切换的会话，显示 core 算好的选项（`cached_options`，`ui_thread.configs_live` 区分，见下面的“能力目录和选择记忆”）；在上面选了，core 记进 `want_config`（`yc_want_put`；ACP 驱动在会话就绪前收到的也这样；换 agent 的意向期间记进 `agent_next_config`），会话启动时生效。附件：Claude 的图片是 base64 的 `image` 块、别的文件写成 `@路径`；Codex 的图片是 `localImage`、别的写进正文；ACP 的图片是 `image` 块（agent 声明了 `image` 能力时），否则 `resource_link`。图片带标签（输入框里的占位 `[图片 N]`）时，每张前面加一个写着标签的文字块，图片在前、正文在后（见 chat-review.md 的“输入框里的图片和引用”）。输入框的附件和发送按钮是 26 的圆形（CUI 的 `cui_composer_opts.button_size` / `.round_buttons`）。
  - `drv_claude.c`：Claude Code 的 stream-json 控制协议。启动参数照抄官方 SDK；这个协议没有公开规范，所以解析要宽松，未知类型直接忽略。
    - **停止不是错误**（2026-12-03，实测 2.1.319）：用户停止后 CLI 回的 `result` 是 `error_during_execution`、`is_error: true`，`errors` 里只有它自己的一行：还没检查提示时停的是 `prompt_check: the turn was stopped before its prompt was checked`，在工具里停的是 `[ede_diagnostic] result_type=… stop_reason=…`。所以 `t->cancel_at`（用户按过停止）时 `error_during_execution` 一律算“已停止”。没有停止时，这两种行算 CLI 的诊断，不当原因：只剩诊断时显示 `core-turn-ended-no-reason`，诊断附在后面。
    - **切换模式 / 模型以 CLI 的答复为准**：`set_permission_mode`、`set_model` 发出后菜单先显示新值，请求号和原值记在 `pend`（`CFG_PENDING` 条的环）；CLI 回 error 时恢复原值，在对话里加一条说明（`core-mode-refused` / `core-model-refused`，附 CLI 原话），不弹没有归属的 toast。别的控制请求出错仍是 toast。
    - **完全访问**：模式里有 `bypassPermissions`，而 CLI 只有用 `--dangerously-skip-permissions` 或 `--allow-dangerously-skip-permissions` 启动时才接受会话中途切到它（否则回 “Cannot set permission mode to bypassPermissions because the session was not launched with …”）。所以一律带 `--allow-dangerously-skip-permissions` 启动：它只允许切换，会话仍从选定的模式开始；策略禁用时 CLI 仍会拒绝，走上一条。
  - `drv_codex.c`：`codex app-server`，换行分隔的 JSON-RPC，不带 `jsonrpc` 字段。字段名以已安装 codex 的 `codex app-server generate-json-schema` 为准。请求必须带 `params`（没有参数也要 `{}`，否则回 “missing field `params`”：2026-11-27 之前 `model/list` 因此一直失败，模型选择从没出现过）。
  - `drv_acp.c`：通用 ACP v1 客户端，不声明 `fs`、`terminal` 两项客户端能力。
    - **`_meta`**（第 15 批第 3 步，2026-12-11，`core/agent/acp_meta.c`，设计 `docs/design/agent/acp-meta.md`）：驱动只按语义问（`yc_acp_meta(AM_*, AMW_*, 对象)`），一张表记各家在哪条消息、哪条路径给它，第一个有值的行赢；路径最深 `YC_ACP_META_DEPTH`（6）段、每段 `YC_ACP_META_PART`（64）字节，超出不跟。现在的行：工具真名（claude-agent-acp 的 `_meta.claudeCode.toolName`、agy 自己的顶层 `name`，`tooldetail.c` 用）、agy 的审查（`session/request_permission` 和 `tool_call_update` 的 `_meta.antigravity.autoReview`）、agy 的套餐（`session/new` 的 `_meta.antigravity.tier`，还没用）、omp 的插话（`initialize` 根上的 `_meta.steering.supported`，第 4 步用）。
    - **插话**（第 4 步）：`initialize` 有 `AM_STEER` 时 `drv_steer` 在一轮进行中发 `session/prompt`，记成 `handover`。实测 omp 19.4.8（12-11，gpt-5.6-luna）：原来那条请求立刻回 `stopReason: "cancelled"`（带它到此为止的用量），工作接着做，剩下的都算在新那条请求上，它回 `end_turn` 时这一轮才结束；插话时正在跑的命令会被 omp 中止、再跑一遍；插话后再停止，新那条也回 `cancelled`。所以原请求回 `cancelled` 而有 `handover` 时不结束这一轮，改等 `handover` 的回复；原请求正常结束（和插话撞上）时这一轮照常结束，`handover` 当成 agent 自己开的一轮（G11），除非 core 这时已经发出了排队的下一条；`handover` 在接手前出错时 `yc_ev_steer_failed`（排到队首）。`yc_acp_can_steer` 给 `mcp.c` 的 `send_to_thread` 判断能不能插。
    - **agy 的审查**：实测（agy 1.5.28，12-11）`accept-edits` 下一条命令被升级时是 `{"decision": "escalated", "mode": "accept-edits", "trigger": {"type": "default_fallback"}}`；`auto` 模式下工作区里外的删除都直接放行、不带 `_meta`。`on_permission` 用 `yc_acp_review_text` 把升级的原因写成请求详情的第一段（`default_fallback` 是 `core-acp-review-fallback`，别的类型 `core-acp-review` 带上类型名），审批卡片（`chat.c` 的 `ask_view_of`）和会话列表的悬停提示（`threadlist.c`）显示时翻译这一段。agy 的命令在 `rawInput.CommandLine`、说明在 `toolSummary`，`yc_detail_acp` 都认（以前卡片显示原始 JSON）。
  - `drv_pi.c`（2026-12-11，设计和实测在 `docs/design/agent/pi.md`）：`pi --mode rpc`，内置条目 `pi`（命令 `pi`，参数 `--mode rpc`）。它不是 JSON-RPC：我们发 `{id, type}`（id 是 `"y<n>"`，经 `yc_rpc_send`），它回 `{type: "response", id, success, data | error}`，事件不带 id。启动带 `--session <会话文件>`（续接；`t->session` 存的是 `get_state` 的 `sessionFile`，不受线程目录影响）、草稿的 `--model provider/id`、`--thinking`、角色背景的 `--append-system-prompt`，然后同时发 `get_state`、`get_available_models`、`get_commands`（60 s 内要有输出，G5）；`get_state` 回来是就绪，再问 `get_available_thinking_levels`。会话文件不在了时 pi 在 stderr 说 “No session found” 就退出：照 G3 换新会话、全量交接。
    - **一轮**：`prompt`（图片是 `images` 的 base64，别的文件写进正文）；回复只表示收下，`disposition: handled`（扩展命令）直接结束；`agent_settled` 才是这一轮结束（`aborted` 为真是停止）；错误看 assistant 的 `message_end` 的 `stopReason: "error"` 和 `errorMessage`（`auto_retry_start` 时清掉）。正文和思考是 `message_update` 的 `text_delta` / `thinking_delta`，消息 id 用“第几条 assistant 消息.contentIndex”。没有我们的轮次时来了 `agent_start`：G11 的 agent 自己开的一轮。
    - **工具**：`tool_execution_start` 把 pi 的工具和参数换成 Claude Code 的名字（bash → Bash、read → Read、edit → Edit 或 MultiEdit、write、grep、find → Glob、ls → LS），行的标题、种类和详情都用 Claude 的那套（`yc_claude_tool_title`、`yc_detail_claude_use`）；`_update` 的 `partialResult` 是到目前为止的全部输出，每个工具记着已交出去的长度（`PI_TOOLS` 个），只把多出来的交给 `yc_ev_tool_output`；`_end` 给全文、`isError`，bash 的 `exit_code` 和 `durationMs` 并进详情。
    - **选项**：模型（`provider/id`，最多 `PI_MODELS` 个，说明写供应商）和思考强度（当前模型的；只有 `off` 时不显示），改用 `set_model` / `set_thinking_level`，以回复为准；没有模式（pi 不问权限）。
    - **插话**：`steer`，这一轮的工具做完、下一次调用模型前送到；失败时 `yc_ev_steer_failed`。停止：`clear_queue` 再 `abort`。我们自己的队列照旧，不用 pi 的 followUp。
    - **“/”命令**：`compact` 加上 `get_commands`（扩展命令、提示模板、`skill:名字` 的技能）；`/compact` 由驱动发 `compact` 命令，`compaction_start/end` → `IT_COMPACT`。
    - **回退**（G8）：每轮人的消息 `message_end` 之后问一次 `get_fork_messages`，最后一条的 `entryId` 记成这一轮的 resume point；回退到第 k 轮就 `fork` 第 k+1 轮的那条（新会话文件，旧的不动），会话空闲时立即做（答复决定回退成不成），否则记进 `resume_at`，下次启动先 fork；回到第 0 轮是新会话。
    - **扩展的对话框**：`select`、`confirm`、`input`、`editor` 变成问题表单（`yc_ev_question`，一个问题 id `q`；confirm 的两项是 `core-pi-yes` / `core-pi-no`，`question.c` 显示时翻译），token 是 `x<方法>\x1f<pi 的 id>`，答复 `extension_ui_response`（`value`、`confirmed` 或 `cancelled`）；最多 `PI_DIALOGS` 个同时等，多的直接取消。带 `timeout` 的到时 pi 自己作罢、不通知，驱动收到下一条消息时把过期的卡片标成 Expired。`notify` 去掉 ANSI，warning / error 记一条说明，info 只进日志（用户的扩展每轮都发）；`setStatus`、`setWidget` 等不画。`extension_error` 记一条说明。
    - **用量**：assistant 的 `message_end` 的 `usage`（含 `cost.total`）进 `yc_ev_spent`；一轮结束后 `get_session_stats` 的 `contextUsage` 是上下文条（压缩后是 null，保持原值），`cost` 是费用。改名双向：`set_session_name` / `session_info_changed`。
    - **没有的**：pi 的 MCP 只能写它自己的配置文件，ycode 不给它 MCP 服务，所以它不能调度（`core.c` 的 `can_dispatch`，输入框和 ACP 一样不提供“交给 agent”）；后台任务（`bg_stop`）没有；空闲休眠照 Claude、Codex 做（能续接）。项目信任（`--approve`）还没定，不传参数，照 pi 自己的设置。

## 能力目录和选择记忆

（2026-12-05，调研和方案见 `research/ycode-agent选择与能力探测.html`，代码在 `core/agent/catalog.c`）之前草稿只能显示“这个 agent 上次会话报告的选项”：没用过的 agent 是空的，只有当时那个模型的思考档位，当前值是谁最后报告的就是谁的（角色线程跑一次 haiku，下一个草稿就是 haiku），说过话后换 agent 要等新会话起来才有选项。

- **能力目录**（每个 agent 一份，`ui_state.agent_catalog`，最多 `CAT_AGENTS` 个、每个 `CAT_MAX` 字节）：CLI 自己列出的模型原样存（Claude 是 `initialize` 的 `models[]`，每个模型带 `supportedEffortLevels`；Codex 是 `model/list` 的 `data`，带 `supportedReasoningEfforts`、`defaultReasoningEffort`、`serviceTiers`），加上 Claude 不选时用的档位（`get_settings` 的 `applied.effort`）和 CLI 版本、时间。每次真会话拿到模型列表都更新（子 agent 的线程不算）。
- **探测**（不开轮次，不调模型）：core 启动、登录 shell 环境就绪后、`CMD_REFRESH_AGENTS` 时，对没有目录或目录超过 `CAT_STALE`（24 小时）的 Claude / Codex agent 逐个探测，每个 `PROBE_SECONDS`（40 s）截止。Claude：照驱动的参数起 CLI，但 `--setting-sources=`（空），只发 `initialize` 和 `get_settings` 两个控制请求，不写 user 消息；2026-12-04 用 2.1.319 核过：不读设置时用户的 SessionStart hook 不跑、不生成会话文件、模型列表和读设置时一样，0.2 s 回来。Codex：照驱动的参数（provider 的 `-c`）起 app-server，`initialize` → `model/list` → 结束，不建线程；核过自定义 provider 下返回的是那个 provider 的 11 个模型，2.7 s。探测进程的环境带 `YCODE_PROBE_RUN=1`（mock 据此不记启动次数）。自测里只探测 `YCODE_PROBE` 列出的 agent（数据目录里也有真实 agent，不能探测它们）；`YCODE_PROBE=off` 都不探测。ACP 没有不建会话的列选项办法（RFD 里的 `session/options` 还没做），用它上次会话报告的。带自己模型列表的 profile（`agents.json` 的 `models`）不探测，照旧。计数 `yc_catalog_probes`、`yc_catalog_probe_fails`。
- **选择记忆**（`ui_state.agent_prefs`，`PREFS_MAX` 字节）：新会话的 agent；每个 agent 的模型、模式和别的选项；每个（agent，模型）的思考强度和速度（`by_model`，每个 agent 最多 `PREFS_MODELS` 个模型）。只记人亲手选的：草稿发出时（`CMD_NEW_THREAD` 的 s4）和会话里改选项（`CMD_SET_CONFIG`）先记成线程的 `pref_pending`，等 agent 报告的 configOptions 里当前值真是这个才记进去（`yc_prefs_confirm`，被拒绝的不记）；角色、bot、被派活的线程、子 agent 的不记。换 agent 真正切过去时，新 agent 记成新会话的 agent。
- **算出来的选项**：`RK_AGENTOPTS` 的 path 是 “agent” 或 “agent \t 模型”，id 是线程（草稿为 0），由 `yc_catalog_options` 算：有目录的 Claude / Codex 直接用驱动的构建函数（`yc_claude_options`、`yc_codex_options`，真会话也用同一个，所以形状一样），模型取 path 里的、线程的 `want_config` / `agent_next_config`、记住的（目录里还有才用）、agent 的默认；思考强度取线程的、记住的这个模型的，再不然是 agent 自己会用的（Claude 的 `get_settings` 值，CLI 默认 medium；Codex 的模型默认），必须是这个模型有的档；模式等别的选项按线程的、记住的，选项里有才用。ACP 用上次报告的再套上这些当前值。“pick:” 是记住的 agent（UI 的 `default_agent` 用，状态栏每帧订阅它）。目录或记忆变化、`want_config` 变化都让 `RK_AGENTOPTS` 重算。
- **UI**：`composer.c` 的 `cached_options` 把草稿当前的模型放进 key，换了模型就拿到那个模型自己的档位（新模型没有原来的档就换成它的默认，没有档位就不显示思考强度）；`opts_path` 记着上一份来自哪个 key（不同 key 的版本号会重）。选了“换给 X”（`EV_AGENT_NEXT`）后输入框显示 X 的选项，在上面选的进 `agent_next_config`（随意向存进 threads 行，“agent \t 模型 \t 选项”），切换时变成 X 会话的 `want_config`；撤销意向时 core 重发原 agent 的 `EV_CONFIG`，意向期间收到的原 agent 的 `EV_CONFIG` 不覆盖显示。
- 自测 `AGENTPICK`（`=1` 和重启后的 `=2`，自己的数据目录，`YCODE_PROBE=mock-claude,mock-codex`）；`fuzz_driver` 在每次输入后用它造出的目录把选项算一遍。

## agent 向人提问

（2026-12-04）agent 问人问题（Claude 的 `AskUserQuestion`、Codex 的 `item/tool/requestUserInput`）不再当成普通审批：驱动把问题交给 `yc_ev_question`（`core/state.c`），它规整成统一的表单（`proto/msg.h` 的 `YC_QUESTIONS_KEY`：每个问题 id、header、question、multi、other、secret、options[label, description]；最多 `YC_QUESTIONS` 个问题、每个 `YC_QUESTION_OPTIONS` 个选项，文字逐项截断），放在一个权限条目的 detail 里；摘要（`EV_SUMMARY` s3）对表单整份发送（`YC_ASK_QUESTIONS`，放不下先去掉描述，再去掉后面的问题），不像别的请求只发开头。条目的选项只给会话列表的行用：只有一个单选问题时是它的各个选项（`answer:<label>`），另外总有“不回答”（`YC_QUESTION_SKIP`，即 `deny`）。界面答复 `answers:{问题 id: [选中的 label 或自己写的字]}`，`yc_question_answers` 把两种写法都解析成同一个对象；驱动各自翻成自己的格式：Claude 是 `updatedInput.answers`（问题原文 → 答案，多个用 “, ” 连起来，和 Claude Code 自己的一样；Claude Code 总接受自己写的答案，所以 `other` 默认开），Codex 是 `{answers: {id: {answers: [...]}}}`（不回答或停止时为空；token 以 `q` 开头区分）。对话里答过的条目写“已回答 · 答案”，`secret` 的问题（Codex 的 `isSecret`）答案只给 agent，条目里记成 “••••”，不进数据库。ACP 没有标准的提问，ACP agent 发来的仍是普通审批。自测 `QUESTION`（`=1` mock-claude，`=2` mock-codex）。

## 工具调用的详情

（2026-12-03，调研和设计见 `research/ycode-工具调用渲染调研.html`）每个工具条目除了 title、kind、input（原始输入）、output（输出文字）之外还有一份 `detail`：统一形状的 JSON（`core/agent/tooldetail.h` 写着字段），对话里的工具行、展开的卡片和审批卡片按它画（`ui/views/toolview.c`），没有的照旧画原始输入。驱动负责翻译，UI 不知道是哪家 agent：

- **Claude**（`drv_claude.c`）：tool_use 时 `yc_detail_claude_use`（Bash 的 command 和 description，Edit/MultiEdit 的 old/new 先算出一个大概的 diff，标 `approx`，Write 的内容当新增；Read 的文件、offset、limit；Grep/Glob 的 pattern、path、glob；WebFetch 的 url、WebSearch 的 query）；结果时读 user 消息的 `tool_use_result`（`yc_detail_claude_result`：Edit/Write 的 `structuredPatch` 是真实行号的 diff，覆盖先前的；Read 的 startLine、numLines、totalLines；Grep/Glob 的 numFiles 和 filenames；WebFetch 的状态码；WebSearch 结果里任何带 title 和 url 的对象；Bash 只在 `interrupted` 时补一句）。一条消息里有不止一个 tool_result 时不知道它属于谁，不用。
- **Codex**（`drv_codex.c`）：`commandExecution` 的 command、cwd、exitCode、durationMs，`commandActions` 里第一个 read 的文件、第一个 search / listFiles 的 query 和 path；`fileChange` 每个文件的 kind（add/delete/update，带 `move_path` 的是移动）和 diff（去掉文件头）；`webSearch` 的 query 和结果。
- **ACP**（`drv_acp.c`，通用）：kind 是 execute 时 rawInput 的 command（字符串或数组）和 description；content 里的 `diff`（oldText 为 null 是新文件）用 `text/linediff.c` 算出带 3 行上下文的 unified diff；`_meta.claudeCode.toolName` 当工具名；kind 是 read 时第一个 location（或 rawInput 的 path）和行号，search 时 rawInput 的 pattern / query / regex 和 path / cwd，fetch 时 url / query。
- 合并（`yc_ev_tool_detail` → `yc_detail_merge`）：对象逐键合并，数组和其余值整个替换；没变就不发。存在 `items.detail`（schema 26），随 `EV_ITEM` 的 blob、`RK_PAGE` 的第五个字符串发出。
- 上限：每个文件的 diff 最多 `YC_DETAIL_DIFF_MAX`（24 KB），超出在行尾截断并记下全长（`cut`，界面提示去这一轮的改动里看）；最多 `YC_DETAIL_FILES`（32）个文件；参与比较的文字超过 1 MB 不算 diff；命令最多 4 KB。`fuzz_tooldetail`；`test_tooldetail`。
- 形状里还有 `read`（path、from、lines、total）、`search`（pattern、in、glob、files，`hits` 最多 `YC_DETAIL_HITS` 50 个）、`fetch`（url、query、code，`results` 最多 50 个）。
- **命令输出边跑边显示**（`state.c` 的 `yc_ev_tool_output`，通用，驱动给片段）：片段马上加到条目的 output 上（NUL 换成 `?`），超过 256 KB 时去掉中间（留开头 16 KB 和后一半，中间一行写去掉了多少字节）；窗口最多每 100 ms 收到一次（一个 `uv_timer`，到时把等着的条目各发一个 `EV_ITEM`，带的是 `yc_out_cut` 的头尾）；不写数据库，结束时驱动给的完整输出替换它（`yc_ev_tool`），工具结束后再来的片段丢掉。Codex 接 `item/commandExecution/outputDelta` 的 `delta`（按字符串收；用真实 codex 还没核实过它是不是 base64）。Claude 的 stream-json 没有工具输出的流；ACP 要实现 `terminal/*` 才有，还没做。自测 `LIVEOUT`（mock-codex 的 “stream output”：30 行，每 0.1 s 一行）。
- 还没做：ACP 的 terminal；Grep 的 content 模式里的行号。

## “/”命令和压缩

- “/”命令和压缩（设计文档第 12 节）：驱动把命令列表统一成 `[{name, description, hint, group}]`（`yc_cmd_add`；Claude 取 `initialize` 的 `commands` 和 `commands_changed`，Codex 是内置的 compact 加 `skills/list` 的技能，ACP 是 `available_commands_update`），按 agent 缓存（`RK_AGENTOPTS` 的 `cmds:<agent>`）；输入框开头打 `/` 出列表（`composer.c` 的 `slash_menu`；它和 `@` 的文件列表都是浮在输入框正上方、和输入框一样宽的弹层（`float_list`，按上一帧输入框的矩形定位），`@` 的行用快速打开的那种（`picker.c` 的 `ui_file_row`：文件种类图标、匹配的字母、灰色的文件夹），按快速打开的模糊匹配排序，↑ ↓ 选、↵ 或点击填进输入框，光标放到末尾、焦点回到输入框（`fill` 设 `caret_end` 和 `want_focus`，2026-12-09 修：以前光标停在原来的位置），Esc 收起），ycode 自己处理 model / effort / fast / rename / clear（`own_command`），其余照文字发给 agent（Claude 的本地命令答复没有流式片段，驱动在一条 assistant 消息之前没有片段时取它的全文）。Codex 驱动把 `/compact` 换成 `thread/compact/start`、`/技能名` 换成技能输入。压缩是条目种类 `IT_COMPACT`（`yc_ev_compact`），画成一条线（`chat.c` 的 `compact_item`）；手动压缩：上下文条的菜单、命令面板（`ui_compact`，agent 有 `compact` 命令时）。

## 标题栏的状态和上下文用量

- 对话页的标题栏（A、C 都有）在标题后面显示运行状态（`header_status`：运行中带计时、启动中、等你答复、出错、后台任务、空闲）和上下文条（`header_context`：占用比例，悬停显示 token 数和费用）；上下文用量由 core 存在 threads 行的 `usage` 列（schema 4，`yc_ev_usage` 改了才写），启动时随线程发出，老会话也有。A 的标题栏不再有终端 / 文件 / 变更按钮（侧栏和底部终端已有）。Codex 的上下文用量取 `last.totalTokens`（缓存的输入本来就算在输入里，2026-11-27 之前多加了一遍）。Claude 的分子是最后一条 assistant 消息的 `input_tokens + cache_read_input_tokens + cache_creation_input_tokens`，分母（12-04 起）取 `result` 的 `modelUsage` 里本会话模型的 `contextWindow`（2.1.319 有；键是模型名，init 的模型名后面带 `[1m]` 之类也认；没有这个模型就取报告里最大的，后台的 Haiku 也在里面），记在会话上；CLI 没报告过时先问 models.dev（供应商档案的模型，`yc_meta_window`），都没有才用 200,000（以前一律写死 200,000，Opus 5.5 这样的大窗口被算成占用很高）；Codex 的 272000 同理（`docs/agents-accounts.md` 的“模型的思考等级和上限”）。费用 core 只传金额（“1.40 USD”），说明文字由界面的 `chat-context-cost` 给（以前 core 发英文 “USD this session”）。界面上的 token 数（上下文条的悬停、压缩那一行、子 agent 行）统一用 `chat.c` 的 `count_text`：K / M / B，不到这个单位的 100 时带一位小数（去掉 “.0”），舍入到 1000 的进到下一个单位（999,500 → 1M）。

## 会话的名字

- 新会话先用第一条消息第一行的前 60 字节当标题（截在字符边界上，`core.c` 的 `cmd_message`）。之后名字和 agent 双向同步（2026-12-07）：
  - **agent → ycode**：Claude 的 `{"type":"system","subtype":"session_title_changed","title"}`（2.1.319：会话已有名字时启动就发一次，之后每次改名发；AI 生成的标题不发）；Codex 的 `thread/name/updated`（`threadName`），以及 `thread/start` / `thread/resume` 回复里的 `thread.name`（null 是没有名字）；ACP 的 `session_info_update`。都进 `yc_ev_title`，和现在的标题一样就不存不发（agent 把我们告诉它的名字说回来时）。
  - **ycode → agent**：`CMD_RENAME_THREAD` 改了标题后调驱动的 `rename`：Claude 发控制请求 `rename_session`（`title`），Codex 发 `thread/name/set`（`threadId`、`name`；会话就绪 `PH_READY` 之后才能发）；ACP 没有这个请求，`rename` 是 NULL。两者都实测过：回复成功，随后 agent 自己发改名通知。
  - **agent 没在运行时改名**：驱动返回 false，core 在线程上记 `rename_pending`，会话就绪时（Claude 的 `init`、Codex 的 thread 回复）由 `yc_rename_flush` 发出去。发出之前 agent 报告的名字（恢复时说的旧名字）一律不采用，所以 ycode 里的改名优先。`rename_pending` 不存库：改名之后、agent 下次启动之前退出 ycode，这次改名就只留在 ycode 里。
- 自测 `THREADNAME`（mock Claude 和 Codex，`YCODE_HIBERNATE_SECONDS=2`）：运行中改名立刻告诉 agent，agent 自己改名后标题跟着变，休眠时改名在下次启动时发出。mock 把收到的名字记在数据目录的 `mock-{claude,codex}-renames`，名字本身存在 `mock-claude-name-<会话>` / `mock-codex-name`，恢复时报告出来。
- AI 生成标题（Claude 的 `generate_session_title`）暂不做（2026-12-07 用户定）。

## 文本任务：问一次、不落盘（`agent/textjob.c`）

设计在 `docs/design/agent/translation.md`（TR2）。给一段提示词、拿回一段流式的文字，不建线程、不经驱动、不产生条目；回复翻译用它，以后别的“问一次”的用途也用它。

- **只认 Claude 和 Codex 协议的 agent**（内置的和基于它们的档案；`yc_textjob_agent`：设置里选了就只用它，没选就 Claude Code，再找第一个装了的 Claude 系、Codex 系）。自测里自动选择只看 `agents.json` 里的（mock），不会碰到本机真实的 CLI；`YCODE_TEXT_REAL` 可以放开。
- **Claude**：`-p --no-session-persistence`，stream-json 双向，`--include-partial-messages`，`--tools=`（一个工具都不给，Skill 也没有），`--strict-mcp-config`，`--setting-sources=`（不读 hooks、CLAUDE.md、插件），`--system-prompt` 换掉自带的系统提示，`--model`、`--effort`。提示词作为一条 user 消息写进 stdin；只读 `stream_event` 的 `text_delta` 和 `result`。不用 `--bare`：它跳过 keychain，订阅登录读不到。
- **Codex**：`app-server`（档案再加 `yc_agent_codex_args` 的 `-c`，key 照旧经环境变量），`initialize` → `thread/start {cwd, ephemeral: true, model, sandbox: read-only, approvalPolicy: never, baseInstructions, developerInstructions: "", config: {project_doc_max_bytes: 0, web_search: disabled}}` → `turn/start {effort}`；读 `item/agentMessage/delta`、`item/completed`（没有增量时用整段）、`turn/completed`、`error`（`willRetry` 的不算结束）；服务端发来的任何请求一律回错误。shell 工具去不掉，靠只读沙箱、从不询问、空目录兜住。不用 `codex exec`：没有逐字增量，也换不了系统提示。
- **目录**：`<数据目录>/agents/<folder>`（翻译是 `agents/translation`），第一次用时建好，里面不放东西。
- **上限**：CLI 的同时 3 个（`YC_TEXTJOB_RUNNING`），直连的另算、同时 6 个（`YC_TEXTJOB_RUNNING_HTTP`，和 `core/net` 每台主机 6 个一致；2026-12-13 从合计 2 个改成分开算，直连的不再排在 CLI 后面：`start_next` 按先来后到取第一个“它那一类还有空位”的），排队 32 个（`YC_TEXTJOB_QUEUE`，满了 `yc_textjob_start` 返回 0；`yc_textjob_req.urgent` 的插到第一个不急的前面，划词翻译用），每个 120 s（到时杀进程组，报 `core-text-timeout`），输出 128 KB（`YC_TEXTJOB_OUT`，按字符截断、标明 cut 后结束）。`yc_textjob_cancel` 杀进程组，回调不再被调；core 退出时全部结束（`yc_textjob_shutdown`），不等。
- **模型和层级的默认**：catalog 里名字像小模型的第一个（haiku、luna、mini、flash、lite、nano、small），再看档案自己的模型表，都没有时 Claude 用 `haiku`、Codex 用档案的起始模型或 CLI 的默认；层级取这个模型列出的第一档（最低），没有就 `low`。
- **计数**：`yc_textjob_get_stats`：开始、完成、失败、取消、超时、拒绝、排队峰值、进出字节和 token。
- 解析在 `agent/textparse.c`（纯函数，单元测试 `test_textjob`、`fuzz_textjob`）。
- 2026-12-09 实测（设计 TR3）：Claude haiku 3.7 s、输入约 1.1K token；Codex（ClaudeUy 档案，gpt-6-luna）app-server 4.8 s、约 8K token；两者都没有在 `~/.claude/projects`、`~/.codex/sessions` 留下会话文件。
- **写提交信息**（2026-12-12 起走文本任务，`git/jobs.c` 的 `message_by_text_job`）：GIT 车道上算出 diff、拼好提示词（`message_prompt`），回到 loop 后用和回复翻译同一个选择（`yc_translate_pick`：设置里的 agent、模型，没设就是 Claude，再到第一个装了的 CLI；可以是直连）起一个文本任务，在空目录 `agents/commit-message` 里跑，结束时去掉代码围栏，经 `EV_GIT_DONE` 交回。测试的替身 `YCODE_TEXT_CMD` 仍在池上同步跑（`write_message`）。

## 直连模型 API（`core/llm/`，2026-12-12）

设计在 `docs/design/agent/api-client.md`（AP1–AP12）。文本任务的 agent 写成 `api:<id>` 时，不起 CLI，直接请求那个端点（`textjob.c` 的 `TJ_HTTP`）：

- **哪些能直连**（`agents.c` 的 `yc_direct_api` / `yc_direct_resolve`）：`agents.json` 里带 `api`（`"chat"` / `"messages"`）、没有 `base` 和 `command` 的条目，即“仅直连”的端点，单独一张表（`g_direct`，最多 32 个），**不是 agent**，开会话的地方都看不到它（界面在 `M.direct`，不在 `M.agents`）；以及带 `url` 的供应商档案：基于 Claude Code 的用 Anthropic Messages，基于 Codex 的一律用 Chat Completions，不管它的 `wire`（大多数中转和厂商两种都给；行不行由“测试直连”说）。
- **协议**（`llm_chat.c`、`llm_messages.c`，纯函数，`fuzz_llm`）：请求体、流里的每个事件、不流式时整个 JSON 都变成同一组事件：正文、思考、工具调用（开始 / 参数 / 结束，按 index 拼；这一版只解析不执行）、用量、结束原因、错误。认不出的字段跳过；连续 16 行不是 JSON 算协议错误；用量里离谱的数（负数、超过 10^15）当 0，位置超过 10^6 当没有（fuzz 抓到过把巨大浮点转 int64 的未定义行为）。
- **各家的差别**（`llm_quirks.c`，按主机的表）：OpenAI 官方 `max_completion_tokens` 和 `reasoning_effort: minimal`（gpt-4 一类除外）；Anthropic 官方 `x-api-key`，其余 Messages 端点用 `Authorization: Bearer`（和 Claude Code 用 `ANTHROPIC_AUTH_TOKEN` 时一样）；智谱 `thinking:{type:disabled}`；通义、硅基流动 `enable_thinking:false`；OpenRouter `reasoning_effort: low`。不在表里的照协议原样发，思考的文字丢掉不显示。
- **执行**（`llm.c`）：地址是基础 URL 加 `/chat/completions`，或加 `/v1/messages`（基础 URL 已经以 `/v1` 结尾就只加 `/messages`）；经 `core/net` 流式收（`sse.c`）。只在还没交出任何东西之前重试：网络的暂时性错误、429（按 `Retry-After`，超过 30 s 不等）、5xx，最多两次；服务器拒绝 `stream_options` 时去掉它再发一次（不算次数）。收到内容之后的失败一律不重试。超过 `max_text` 就截断结束（DONE，`cut`）。服务器的错误原话截到 500 字节交给界面。
- **文本任务里**：模型取设置里选的，没选就取档案模型里名字像小模型的（mini、flash、haiku…），再不行取第一个；思考关掉；`max_tokens` 按输出上限估；用量写进 `usage.db`（下面）。
- **测试直连**（`agent/direct.c`，`CMD_DIRECT_TEST`）：用它的第一个模型发一个 `max_tokens` 1 的请求，结果（可用 / 未通过和服务器原话的前 200 字节 / 测试中）记在数据目录的 `direct.json`（不写进 `agents.json`），随 `RK_AGENTS` 的 `direct`、`direct_why` 发给界面：供应商卡片上显示“直连：可用 / 未通过 — 原话”，翻译设置里未通过的置灰。
- **实测**（12-12，MiniMax `api.minimaxi.com/v1`，`MiniMax-M4`，自测 DIRECTREAL）：测试直连通过；一段回复译成中文，从点开到译文完成 0.96–1.7 s（起 CLI 时通常要几秒）。

## 边界

- **只驱动用户本机已安装的 agent。** 依赖 Node 的 agent（Gemini、Copilot、Qwen、Grok 等）只有在检测到本机有 Node 和对应 CLI 时才启用，应用不安装也不捆绑 Node。只启动用户自己登录过、未经修改的 CLI；订阅登录（`/login`、`codex login`）只由 CLI 自己做，ycode 不碰 OAuth 凭据。**第三方 API 的 key 由 ycode 保存**（2026-11-29 用户决定，照常规做法）：设置里输入的 key 直接写进数据目录的 `agents.json`（0600），启动 agent 时经环境变量交给它（Claude Code 的 `ANTHROPIC_AUTH_TOKEN`，Codex 的 `env_key` 指向的 `YCODE_PROVIDER_KEY`），不进命令行参数、数据库、日志和发给窗口的消息（窗口只拿到 `key_hint`）；也可以写成 `${名字}` 从 shell 环境取。界面上不使用 “Claude Code” 作为本产品的名字。
- **添加项目时确认工作区信任**（`actions.c` 的信任对话框）：agent 会不经确认执行项目里的 hook 和 MCP 服务器。
- **能力如实声明**：权限模式只暴露 agent 原生支持的；按用户设置自动应答审批是允许的，但不能把它当成一种“原生模式”展示。

## 厂商标志

- agent 和模型厂商的标志（设计文档第 3 节）：`third_party/lobe-icons`（MIT）里只放用到的单色 SVG，`tools/gen-brand-icons.py` 把路径展平成多边形生成 `src/ui/look/brandicons_table.c`（生成文件，不手改；`run.sh` 用 `--check` 检查），运行时 `look/brandfill.c` 按偶奇或非零规则填成遮罩（不依赖 CUI，`test_brandfill`），`icons.c` 的 `ui_icon_brand` 按尺寸缓存成纹理着色画出；`yc_brand_for` 按 agent id 或模型名认厂商。用在会话列表的行（原来的对话图标）和输入框的 agent 名字前；认不出的照旧。新加一个标志：把 SVG 放进 `third_party/lobe-icons/icons/`，重新生成，在 `yc_brand_for` 里加名字。
