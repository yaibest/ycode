# pi 驱动（PI1–PI12）

[设计总览](../README.md) · [会话的代为同意](auto-approve.md) · [ACP 的 `_meta`](acp-meta.md)

2026-12-11 调研，**用户 12-11 定：要做**。**进度**：12-11 做了 PI12 的第 1–4 步（`src/core/agent/drv_pi.c`，实现说明在 `docs/agents.md` 的 `drv/pi.c` 一条）；第 5 步（项目信任）等用户定，第 6 步（导入）以后做。和下面不同的地方：`t->session` 存会话文件的路径而不是 id（`--session` 认路径，线程换了目录也找得到）；pi 拿不到 ycode 的 MCP 服务（只能写它自己的配置），所以不能调度；`notify` 的 info 只进日志。依据：本机 pi 1.9.0（`@earendil-works/pi-coding-agent`，Homebrew 的 Node 包）自带的 `docs/rpc.md`、`rpc-commands.md`、`json.md`、`rpc-extension-ui.md`、`security.md`、`extensions.md` 和 `pi --help`；12-11 用真实 pi 跑过 RPC（见“实测”）。

## 实测（12-11，pi 1.9.0，本地 Ollama `qwen3:4b`，不花额度）

探针脚本带一个测试用的扩展（`tool_call` 里 bash 含 `rm ` 时 `select`、`write` 时带 4 秒 timeout 的 `confirm`），会话放在临时的 `--session-dir`。

- **`partialResult` 是累计的**：bash 的每个 `tool_execution_update` 带到目前为止的全部输出（`line1\n` → `line1\nline2\n` → …），第一个是空的 `content: []`。驱动只把比上次多出来的尾巴交给 `yc_ev_tool_output`；新的不以旧的开头时（工具换了内容）整个替换。
- `tool_execution_end` 的 bash 结果另有 `structuredContent`：`exit_code`、`wall_time_seconds`、`truncated`、`full_output_path`；还有 `durationMs`。
- **同一条回复里的多个工具并行**：`tool_execution_start` 依次来，各自的 update / end 交错。按 `toolCallId` 对。
- **插话**：模型还在想时发的 `steer` 回 `disposition: "queued"` 并发 `queue_update`；这一轮的工具调用做完（`turn_end`）后、下一次调用模型前送到，表现为一条 `message_start/end`（`role: "user"`）。
- **运行中发 `prompt` 不带 `streamingBehavior`**：回 `success: false`，“Agent is already processing…”。
- **停止**：`abort` 0.06 秒回复，紧接着 `message_end`（assistant，`stopReason: "aborted"`、`errorMessage: "Request was aborted"`）、`turn_end`、`agent_end`、`agent_settled {aborted: true}`。
- **一轮的结尾**：`turn_end` → `agent_end` → （扩展的 notify 等）→ `agent_settled`。`agent_end` 带整段对话（包括系统提示），很大，不解析。
- **模型出错**（把模型换成不能聊天的 `bge-m3`）：没有 `message_update` 的 `error`，只有 `message_end`（assistant，`content: []`、`stopReason: "error"`、`errorMessage` 是服务端原话），之后照常 `agent_settled {aborted: false}`。所以错误看 `message_end` 的 `stopReason`。
- **扩展对话框**：`select` 收到 `{"value":"Allow"}` 后放行；带 `timeout` 的 `confirm` 没人答，4 秒后 pi 自己按“否”处理（工具结果 `isError`、文字是扩展给的原因），**不通知客户端**，所以卡片要按 `timeout` 自己过期。
- **用户自己装的扩展很吵**：启动和每轮都有一串 `setStatus` / `setWidget`（带 ANSI 颜色）和 `notify`（比如每轮一条“总用时 …”）。`setStatus` / `setWidget` 一律忽略；`notify` 去掉 ANSI 后只把 warning / error 记进对话，info 只进日志。
- **启动**：`get_state` 回复之前就会收到扩展的请求；`get_state` 给 `sessionId`、`sessionFile`、`sessionName`、`thinkingLevel`、完整的模型对象（`contextWindow`、`reasoning`、`thinkingLevelMap`、`input`）。
- **思考强度**：`--thinking off` 对 qwen3 无效（它的 `thinkingLevelMap.off` 是 null），`get_available_thinking_levels` 给 `minimal…high`，当前值落到 `minimal`。强度一律以 pi 报的为准。
- **续接**：`--session <id>` 启动后 `get_state` 的 `sessionId` 相同、`messageCount` 和 `sessionName` 都在。
- **分叉**：`get_fork_messages` 列出每条人的消息（**插话的也算**）的 `entryId`；`fork {entryId}` 回这条消息的原文，`sessionId` 变成新的，新会话停在那条消息之前。
- **“/”命令**：`get_commands` 只有扩展命令、提示模板和技能（`skill:名字`），没有 `/compact` 这类内置的（那是终端界面的），所以压缩由驱动自己发 `compact`。
- 模型列表 16 个（Ollama 3 个、openai-codex 10 个、一个扩展加的 router 3 个），每个带 `contextWindow`、`cost`、`reasoning`、`input`。
- stderr 有 `[Providers] Registered 3 Ollama model(s).` 这类扩展打印的行，stdout 只有协议记录。

pi 是一个 Node 写的 coding agent。omp（oh-my-pi）是它的分支，已经通过 ACP 接进来了（`omp acp`）。pi 本身没有 ACP，结构化的接口是 `pi --mode rpc`：stdin 和 stdout 上逐行传 JSON。

## 结论

- **好接**：协议有完整文档，比 Claude 的 stream-json 清楚；命令和事件和 `yc_driver` 基本一一对应。还有两样 ACP 做不到的：原生插话和工具输出的实时流。
- **工作量中等偏低**：`drv/pi.c` 估计 700–1000 行，加一个 mock、`fuzz_driver` 的一个分支、自测。比 Codex 驱动简单（不用生成 schema）。
- **真正要定的是权限**：pi 没有审批（PI7），以及项目信任怎么传（PI8）。

## PI1 进程和传输

- 启动：`pi --mode rpc`，加上 `--session <id>`（续接）或什么都不加（新会话），`--model`、`--thinking`（草稿的选择），`--approve` / `--no-approve`（PI8）。每个线程一个进程，`cwd` 是线程的目录。
- 分帧：**只按 LF 分**，去掉前面的 CR；不能把 U+2028 / U+2029 当成换行（JSON 字符串里合法）。`third_party/yagent/src/rpc/jsonl.c` 按字节找 `\n`，符合要求；每行长度上限沿用驱动现有的。
- stdout 只有协议记录，诊断在 stderr（照现有驱动收进日志尾巴）。pi 会对 stdout 做背压：我们一直读就行。
- 关闭：关 stdin 请求有序退出（pi 会等手上的事做完），截止时间到了再 SIGTERM，再到再杀进程组，和其他驱动一样走 `ya_rpc` 的关闭。
- 依赖 Node：按 CLAUDE.md，只在检测到本机有 Node 和 `pi` 时启用（`agents.c` 的内置条目，像 omp 一样）。

## PI2 请求和回复

- 我们发的命令带字符串 `id`，pi 回 `{"type":"response","id","command","success","data"|"error"}`，按 id 对，不按顺序。
- 解析不了的 JSON 回 `command: "parse"`、没有 id，记日志。
- `prompt` 的回复只表示“收下了”（`data.disposition`：`started` / `queued` / `handled`），**不是这一轮结束**。`handled`（扩展命令自己处理了）时这条消息不开一轮，直接结束。

## PI3 命令和 `yc_driver` 的对应

| ycode | pi |
|---|---|
| 发送 | `prompt`（`message`，图片放 `images`：`{type:"image", data: base64, mimeType}`） |
| 插话（`drv_steer`） | 运行中发 `steer`（或 `prompt` 带 `streamingBehavior:"steer"`）：这一轮的工具调用做完后、下一次调用模型之前送到。条目 `IT_STEER` |
| 排队 | **用 ycode 自己的队列**，不用 pi 的 `followUp`，不让两边各有一个队列 |
| 停止 | 先 `clear_queue`（只防万一，按上一条 pi 的队列应该总是空的），再 `abort`（等 pi 空闲后才回复） |
| 模型 | `get_available_models` → configOptions 的 `model`，值写成 `provider/id`；改用 `set_model {provider, modelId}` |
| 思考强度 | 换模型后 `get_available_thinking_levels` → `thought_level`（`["off"]` 时不显示）；改用 `set_thinking_level`；pi 自己改了发 `thinking_level_changed` |
| 模式 | **没有**：pi 没有权限模式，不报告 `mode`（plan 模式是扩展，PI9） |
| “/”命令 | `get_commands`（扩展命令、提示模板、技能），照 `yc_cmd_add` 的形状；运行时照文字发 `prompt` |
| 压缩 | `compact`；`compaction_start/end` → `IT_COMPACT` |
| 改名 | `set_session_name`；pi 自己改了发 `session_info_changed` → `yc_ev_title` |
| 续接 | `get_state` 的 `sessionId` 记成 `t->session`，下次带 `--session <id>` 启动 |
| 回退 | `get_fork_messages`（每条人的消息的 `entryId`）+ `fork {entryId}`：在那条消息之前分出一个新会话，`can_rollback` 为真 |
| 用量 | 见 PI5 |

## PI4 事件和条目

| pi 事件 | ycode |
|---|---|
| `agent_start` / `turn_start` | 这一轮开始（`turn_start` 是 pi 的“一次模型回复 + 它的工具调用”，比 ycode 的一轮小，不当成新一轮） |
| `message_update` 的 `text_delta` / `thinking_delta` | `yc_ev_text`（思考是 thought）。消息 id 用“这条消息的序号 + `contentIndex`”拼出来 |
| `text_end` / `thinking_end` / `message_end` | 用完整内容替换拼出来的那段（文档要求以它为准） |
| `toolcall_start/delta/end` | 不直接出条目，等 `tool_execution_start`（参数在那里是完整的） |
| `tool_execution_start` | `yc_ev_tool`（运行中，`toolName` + `args`）；bash 的 `command`、read/edit/write 的 `path` 进 `tooldetail` |
| `tool_execution_update` 的 `partialResult` | `yc_ev_tool_output`。bash 的是累计的（实测），驱动只交新多出来的尾巴 |
| `tool_execution_end` | `yc_ev_tool`（完成或出错，`isError`；有 `durationMs`） |
| `agent_end` | **不是**一轮结束：后面可能还有重试、溢出后的压缩、插话 |
| `agent_settled` | 一轮结束（`aborted` 为真时是停止） |
| `auto_retry_start/end` | 标题栏状态里写“重试中（第 N 次）”，不结束这一轮 |
| `queue_update` | 只记日志（按 PI3，pi 的队列应该总是空的） |
| `extension_error` | 一条 `IT_INFO`（扩展的路径和错误），不当成这一轮失败 |
| `extension_ui_request` | PI7 |

模型这边的错误（`message_update` 里 `error` 或 `message_end` 的 `stopReason`）按现有驱动的做法显示原话。

## PI5 用量和上下文

- `message_update.usage`：这次回复的累计用量（`input`、`output`、`cacheRead`、`cacheWrite`、`cost.total`），流式期间可能一直是 0、到结束才有。
- 一轮结束时发一次 `get_session_stats`：`contextUsage.tokens / contextWindow` → `yc_ev_usage` 的分子分母，`cost`（USD）→ 费用。压缩后 `contextUsage.tokens` 是 null，这时保持旧值、标为待更新。
- 模型对象里有 `contextWindow` 和每百万 token 的价格，能力目录（`agent_catalog`）照存，不用再问 models.dev。

## PI6 会话文件

- pi 的会话存在它自己的目录（`~/.pi/agent/sessions`，一个会话一个 jsonl，追加式的树）。**不加 `--session-dir`、不加 `--no-session`**：会话留在 pi 自己那里，用户之后在终端里 `pi --session <id>` 也能接着用，和 Claude、Codex 一样。
- 导入已有会话（`import.c`）以后可以加 pi 的格式（`docs/session-format.md`）；不在第一步做。

## PI7 权限：pi 没有审批

pi 的 `security.md` 写得很明确：它不会在每次调用工具前询问，安全要靠沙箱、容器、单独的账号。所以：

- **能力如实声明**：pi 的会话不显示模式块；agent 的说明里写一句“pi 不询问权限，工具直接执行”。[代为同意](auto-approve.md) 对它没有意义，不显示。
- **通用地支持扩展的对话框**（`extension_ui_request`）：pi 的扩展可以在 `tool_call` 事件里拦下调用、弹对话框，RPC 模式下对话框变成发给我们的请求。ycode 只负责显示和回答，这样用户自己装的权限扩展（pi 自带例子 `examples/extensions/permission-gate.ts`）就能在 ycode 里出卡片：

| `method` | ycode | 回答 |
|---|---|---|
| `select`（`title`、`options[]`） | `yc_ev_question` 的单选表单 | `{"type":"extension_ui_response","id","value":"<选中的>"}` |
| `confirm`（`title`、`message`） | 两个选项的表单（是 / 否） | `{..., "confirmed": true/false}` |
| `input`（`title`、`placeholder`） | 只有“自己写”的表单 | `{..., "value"}` |
| `editor`（`title`、`prefill`） | 同 input，多行，预填 | `{..., "value"}` |
| 不回答、停止 | 表单的“不回答” | `{..., "cancelled": true}` |
| `notify` | warning / error 去掉 ANSI 后记一条 `IT_INFO`；info 只进日志（用户的扩展每轮都发，实测） | 不回答 |
| `setStatus`、`setWidget`、`setTitle`、`set_editor_text` | 先忽略（记日志） | 不回答 |

  - 请求里有 `timeout` 时 pi 自己到时作罢，ycode 收到“不再等了”的信号前不知道：到时间后把卡片标成“已过期”，答了也不发。
  - 这类对话框分不出哪一项是“允许”，所以**不代答**，和“问人的问题不代答”一致；J52 的到时拒绝回 `cancelled`。
- 我们**不写** TS 扩展（ycode 自己的代码只用 C）。如果以后要 ycode 自带一个权限扩展，要先问用户。

## PI8 项目信任

- pi 在项目里看到 `.pi/settings.json`、`.pi/extensions`、`.pi/mcp.json` 等时要做信任决定；RPC 模式没法弹提示，不加参数时按它的全局设置（默认跳过这些）。
- **待定**：ycode 添加项目时已经确认过工作区信任，是否就此传 `--approve`？项目的扩展是会执行的代码，传了就等于 ycode 的信任也覆盖它们。建议：信任过的项目传 `--approve`，并在信任对话框的文字里加一句“包括项目里 agent 的扩展和 MCP”；没信任的传 `--no-approve`。
- `AGENTS.md`、`CLAUDE.md` 不受信任控制，pi 总会读，和别的 agent 一样。

## PI9 账号和环境

- 订阅登录由 `pi auth` 自己完成，凭据在 pi 自己的目录，ycode 不碰；用现有的“在窗口里登录 CLI”（`login.c`）。
- API key：pi 从环境变量读，档案照现有做法经环境变量交给它，不用 `--api-key`（会进命令行）。
- `--agent-dir` 可以给多账号的档案用（像 Claude 的 `home`），第一步不做。
- plan 模式等是扩展提供的，扩展注册的参数（`pi --help` 里 “Extension CLI Flags”）不碰。

## PI10 上限和健壮性

- 每行上限、每个工具输出的上限沿用 `yc_ev_tool_output`（256 KB 去中间）和驱动现有的常量。
- 未知的事件类型、未知的 `assistantMessageEvent.type` 忽略；pi 改得快（文档写着以本机 `pi --help` 为准），字段一律宽松解析。
- `extension_ui_request` 同时在等的最多 8 个，多的直接回 `cancelled` 并记日志。
- `fuzz_driver` 加 pi 分支（字节 0 选驱动），种子覆盖：截断的行、超长的 delta、`partialResult` 不是对象、`extension_ui_request` 缺 id。

## PI11 测试

- `tests/mock_pi.py`：认 `prompt`、`steer`、`abort`、`get_available_models`、`get_available_thinking_levels`、`set_model`、`set_thinking_level`、`get_state`、`get_session_stats`、`get_commands`、`fork`、`get_fork_messages`、`set_session_name`；能发 bash 的 `tool_execution_update`、`extension_ui_request`（select、confirm、input、notify）、`auto_retry_*`、`extension_error`。
- 自测：现有的 agent 场景用 mock-pi 跑一遍（发送、停止、插话、换模型和强度、压缩、改名、续接、回退）；新场景 PIUI：`select` 出表单、答了回 `value`、`timeout` 到了标过期。
- 真实 pi 跑一次（CLAUDE.md：最便宜的模型、`--thinking off`），核对 PI4 的 `partialResult` 和 `agent_settled` 的时机，结果写回本篇。

## PI12 步骤

1. ~~用真实 pi 跑一次 RPC~~（12-11 做了，见“实测”）。
2. `drv/pi.c` 的发送、事件、停止、续接、模型和强度、用量；`agents.c` 的条目和检测；厂商标志；mock 和 `fuzz_driver`。
3. 插话、“/”命令、压缩、改名、回退。
4. `extension_ui_request`（PI7）。
5. 项目信任（PI8，等用户定）。
6. 导入已有会话（以后）。
