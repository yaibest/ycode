# agent：驱动、配置项、“/”命令、标题栏状态

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 驱动接口和配置项

- **agent 接入通过驱动接口**（`core_internal.h` 里的 `yc_driver`）。驱动只通过 `yc_ev_*` 报告事件，不直接操作 item；配置项统一用 ACP 的 `configOptions` 形状，按 `category` 分：`mode`、`model`、`thought_level`（思考强度）是 ACP 的，`_speed`（速度档）是 ycode 自己的；只报告这次会话真的有的（按当前模型：Claude 取 `initialize` 的 `models[].supportedEffortLevels`，当前值用 `get_settings` 的 `applied.effort`，改用 `apply_flag_settings {effortLevel}`，立即生效；Codex 取 `model/list` 的 `supportedReasoningEfforts` 和 `serviceTiers`，当前值先用 `thread/start` 回复里的 `reasoningEffort` / `serviceTier`，选了就在每次 `turn/start` 带上 `effort` / `serviceTier`，`"default"` 是标准速度）；强度的名字用 `yc_effort_name`。输入框底部一行是紧凑的选择块（kit 的 `kit_chip`：标志、文字、小箭头，左右各 6）：agent 是“标志 + 名字”一块（会话开始后只显示），模式等各一块，模型和思考强度是连成一体的两块（`KIT_CHIP_LEFT` / `_RIGHT`，平时和别的块一样没有外框，中间一道细线，各自悬停、各开各的菜单：“GPT-6-Sol | 中”），速度是一个闪电开关，提示里是 agent 自己对它的说明（“2x speed, increased usage”）；这些菜单带动画（`kit_menu_opts.motion`，CUI 的 `cui_popover_opts.motion`，其余菜单仍是 Winc 的无动画）。模型有 `MODEL_SEARCH_AT`（7）个以上时菜单顶部有搜索框（名字或值，不分大小写），列表最多 `MODEL_ROWS`（10）行高、超出滚动，打开时滚到当前那个。还没有会话的线程（重启后的老会话）和草稿一样显示这个 agent 上次报告的选项（`cached_options`，`ui_thread.configs_live` 区分）；在上面选了，core 记进 `want_config`（`yc_want_put`；ACP 驱动在会话就绪前收到的也这样），会话启动时生效。选择不随会话保存到下次运行（模式、模型也一样），见 `research/ycode-对话页优化设计.html` 第 2 节。附件：Claude 的图片是 base64 的 `image` 块、别的文件写成 `@路径`；Codex 的图片是 `localImage`、别的写进正文；ACP 的图片是 `image` 块（agent 声明了 `image` 能力时），否则 `resource_link`。图片带标签（输入框里的占位 `[图片 N]`）时，每张前面加一个写着标签的文字块，图片在前、正文在后（见 chat-review.md 的“输入框里的图片和引用”）。输入框的附件和发送按钮是 26 的圆形（CUI 的 `cui_composer_opts.button_size` / `.round_buttons`）。
  - `drv_claude.c`：Claude Code 的 stream-json 控制协议。启动参数照抄官方 SDK；这个协议没有公开规范，所以解析要宽松，未知类型直接忽略。
    - **停止不是错误**（2026-12-03，实测 2.1.319）：用户停止后 CLI 回的 `result` 是 `error_during_execution`、`is_error: true`，`errors` 里只有它自己的一行：还没检查提示时停的是 `prompt_check: the turn was stopped before its prompt was checked`，在工具里停的是 `[ede_diagnostic] result_type=… stop_reason=…`。所以 `t->cancel_at`（用户按过停止）时 `error_during_execution` 一律算“已停止”。没有停止时，这两种行算 CLI 的诊断，不当原因：只剩诊断时显示 `core-turn-ended-no-reason`，诊断附在后面。
    - **切换模式 / 模型以 CLI 的答复为准**：`set_permission_mode`、`set_model` 发出后菜单先显示新值，请求号和原值记在 `pend`（`CFG_PENDING` 条的环）；CLI 回 error 时恢复原值，在对话里加一条说明（`core-mode-refused` / `core-model-refused`，附 CLI 原话），不弹没有归属的 toast。别的控制请求出错仍是 toast。
    - **完全访问**：模式里有 `bypassPermissions`，而 CLI 只有用 `--dangerously-skip-permissions` 或 `--allow-dangerously-skip-permissions` 启动时才接受会话中途切到它（否则回 “Cannot set permission mode to bypassPermissions because the session was not launched with …”）。所以一律带 `--allow-dangerously-skip-permissions` 启动：它只允许切换，会话仍从选定的模式开始；策略禁用时 CLI 仍会拒绝，走上一条。
  - `drv_codex.c`：`codex app-server`，换行分隔的 JSON-RPC，不带 `jsonrpc` 字段。字段名以已安装 codex 的 `codex app-server generate-json-schema` 为准。请求必须带 `params`（没有参数也要 `{}`，否则回 “missing field `params`”：2026-11-27 之前 `model/list` 因此一直失败，模型选择从没出现过）。
  - `drv_acp.c`：通用 ACP v1 客户端，不声明 `fs`、`terminal` 两项客户端能力。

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

- “/”命令和压缩（设计文档第 12 节）：驱动把命令列表统一成 `[{name, description, hint, group}]`（`yc_cmd_add`；Claude 取 `initialize` 的 `commands` 和 `commands_changed`，Codex 是内置的 compact 加 `skills/list` 的技能，ACP 是 `available_commands_update`），按 agent 缓存（`RK_AGENTOPTS` 的 `cmds:<agent>`）；输入框开头打 `/` 出列表（`composer.c` 的 `slash_menu`；它和 `@` 的文件列表都是浮在输入框正上方、和输入框一样宽的弹层（`float_list`，按上一帧输入框的矩形定位），`@` 的行用快速打开的那种（`picker.c` 的 `ui_file_row`：文件种类图标、匹配的字母、灰色的文件夹），按快速打开的模糊匹配排序，↑ ↓ 选、↵ 填进输入框、Esc 收起），ycode 自己处理 model / effort / fast / rename / clear（`own_command`），其余照文字发给 agent（Claude 的本地命令答复没有流式片段，驱动在一条 assistant 消息之前没有片段时取它的全文）。Codex 驱动把 `/compact` 换成 `thread/compact/start`、`/技能名` 换成技能输入。压缩是条目种类 `IT_COMPACT`（`yc_ev_compact`），画成一条线（`chat.c` 的 `compact_item`）；手动压缩：上下文条的菜单、命令面板（`ui_compact`，agent 有 `compact` 命令时）。

## 标题栏的状态和上下文用量

- 对话页的标题栏（A、C 都有）在标题后面显示运行状态（`header_status`：运行中带计时、启动中、等你答复、出错、后台任务、空闲）和上下文条（`header_context`：占用比例，悬停显示 token 数和费用）；上下文用量由 core 存在 threads 行的 `usage` 列（schema 4，`yc_ev_usage` 改了才写），启动时随线程发出，老会话也有。A 的标题栏不再有终端 / 文件 / 变更按钮（侧栏和底部终端已有）。Codex 的上下文用量取 `last.totalTokens`（缓存的输入本来就算在输入里，2026-11-27 之前多加了一遍）。Claude 的分子是最后一条 assistant 消息的 `input_tokens + cache_read_input_tokens + cache_creation_input_tokens`，分母（12-04 起）取 `result` 的 `modelUsage` 里本会话模型的 `contextWindow`（2.1.319 有；键是模型名，init 的模型名后面带 `[1m]` 之类也认；没有这个模型就取报告里最大的，后台的 Haiku 也在里面），记在会话上；CLI 没报告过时先问 models.dev（供应商档案的模型，`yc_meta_window`），都没有才用 200,000（以前一律写死 200,000，Opus 5.5 这样的大窗口被算成占用很高）；Codex 的 272000 同理（`docs/agents-accounts.md` 的“模型的思考等级和上限”）。费用 core 只传金额（“1.40 USD”），说明文字由界面的 `chat-context-cost` 给（以前 core 发英文 “USD this session”）。界面上的 token 数（上下文条的悬停、压缩那一行、子 agent 行）统一用 `chat.c` 的 `count_text`：K / M / B，不到这个单位的 100 时带一位小数（去掉 “.0”），舍入到 1000 的进到下一个单位（999,500 → 1M）。

## 边界

- **只驱动用户本机已安装的 agent。** 依赖 Node 的 agent（Gemini、Copilot、Qwen、Grok 等）只有在检测到本机有 Node 和对应 CLI 时才启用，应用不安装也不捆绑 Node。只启动用户自己登录过、未经修改的 CLI；订阅登录（`/login`、`codex login`）只由 CLI 自己做，ycode 不碰 OAuth 凭据。**第三方 API 的 key 由 ycode 保存**（2026-11-29 用户决定，照常规做法）：设置里输入的 key 直接写进数据目录的 `agents.json`（0600），启动 agent 时经环境变量交给它（Claude Code 的 `ANTHROPIC_AUTH_TOKEN`，Codex 的 `env_key` 指向的 `YCODE_PROVIDER_KEY`），不进命令行参数、数据库、日志和发给窗口的消息（窗口只拿到 `key_hint`）；也可以写成 `${名字}` 从 shell 环境取。界面上不使用 “Claude Code” 作为本产品的名字。
- **添加项目时确认工作区信任**（`actions.c` 的信任对话框）：agent 会不经确认执行项目里的 hook 和 MCP 服务器。
- **能力如实声明**：权限模式只暴露 agent 原生支持的；按用户设置自动应答审批是允许的，但不能把它当成一种“原生模式”展示。

## 厂商标志

- agent 和模型厂商的标志（设计文档第 3 节）：`third_party/lobe-icons`（MIT）里只放用到的单色 SVG，`tools/gen-brand-icons.py` 把路径展平成多边形生成 `src/ui/look/brandicons_table.c`（生成文件，不手改；`run.sh` 用 `--check` 检查），运行时 `look/brandfill.c` 按偶奇或非零规则填成遮罩（不依赖 CUI，`test_brandfill`），`icons.c` 的 `ui_icon_brand` 按尺寸缓存成纹理着色画出；`yc_brand_for` 按 agent id 或模型名认厂商。用在会话列表的行（原来的对话图标）和输入框的 agent 名字前；认不出的照旧。新加一个标志：把 SVG 放进 `third_party/lobe-icons/icons/`，重新生成，在 `yc_brand_for` 里加名字。
