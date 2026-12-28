# 自研 agent 的运行时：最小版（AP11 第一步）

**12-28：将由第 31 批第 2a 步取代**，新的设计在[循环、会话文件、审批、工具](../yagent/loop.md)。这一版没有程序用过，那一步做完就删。

2026-12-21，第 18 批第 6 步。用户定：按我的判断做最小版，设计和实现一起写。[api-client.md](api-client.md) 的 AP11 列了自研 agent 还要加的东西，这一步只做其中的**工具调用循环和审批**，放在 YAgent 里（`third_party/yagent/src/run/`），直接用 `llm/` 的直连客户端。多轮历史的压缩、图片、提示缓存、Responses 协议、结构化输出不在这一步。

这一步不接进 ycode 的界面：会话仍只由 CLI 驱动（CLAUDE.md 的方向不变）。它是给以后的自研 agent、bot 的自动化用的库，先用单元测试把循环的行为钉住。

## R1 请求的形状：工具和工具消息

`ya_llm_req` 加两样，旧的文本任务不填，请求体逐字节和原来一样：

- `tools` / `ntools`：每个工具的名字、说明、参数的 JSON Schema（一个对象的文本）。
- `ya_llm_msg` 加 `calls` / `ncalls`（assistant 这一轮要的工具调用：id、名字、参数的 JSON 文本）和 `call_id`（`role` 是 `"tool"` 时：这是哪次调用的结果）。

两种协议的编法：

| | Chat Completions | Anthropic Messages |
|---|---|---|
| 工具 | `tools: [{type: "function", function: {name, description, parameters}}]` | `tools: [{name, description, input_schema}]` |
| 模型要的调用 | assistant 消息的 `tool_calls: [{id, type: "function", function: {name, arguments}}]`，没有文字时 `content` 是 null | assistant 的 `content` 是块的数组：文字块（有才放），再每个调用一个 `tool_use`（`input` 是解析后的参数，解析不了就是 `{}`） |
| 结果 | 每个结果一条 `{role: "tool", tool_call_id, content}` | 连着的几条结果并成一条 user 消息，`content` 是 `tool_result` 块（`tool_use_id`、`content`）的数组 |

解码不用改：`TOOL_START`（名字、id）、`TOOL_ARGS`（参数的片段）、`TOOL_END` 本来就有，`DONE` 的 `finish` 是 `YA_LLM_TOOL` 时说明模型在等结果。

## R2 循环

`ya_run_start(选项, 第一条消息)` 开始一次运行，之后全在 loop 上：

1. 用历史（system、user、之前每轮的 assistant 和工具结果）发一次请求，文字和思考边到边报（`YA_RUN_TEXT`、`YA_RUN_REASONING`）。
2. 请求结束：这一轮的文字和调用记进历史。`finish` 不是 `YA_LLM_TOOL`，或者没有调用：运行结束（`YA_RUN_DONE`，带上 finish）。
3. 按模型给的顺序**一个一个**处理调用（不并行：结果的顺序和副作用都确定）：
   - 不认识的工具、参数不是 JSON 对象：不执行，结果是一句错误，照样送回给模型（让它改）。
   - 工具的策略 `YA_TOOL_DENY`：不执行，结果说“不允许”。
   - `YA_TOOL_AUTO`（或整个运行开了 `auto_approve`）：直接执行。
   - `YA_TOOL_ASK`：报 `YA_RUN_ASK`，等程序 `ya_run_answer(运行, 调用, 允许与否)`；不允许时结果说“使用者拒绝了”，不执行。
   - 执行：调工具的 `run`，工具做完（马上或之后）调 `ya_run_tool_done(运行, 调用, 成功与否, 文字)`。每个结果报 `YA_RUN_RESULT`。
4. 这一轮的结果都有了：回到 1。

## R3 上限（到了怎么办）

| 上限 | 默认 | 到了 |
|---|---|---|
| `max_steps`：请求的轮数 | 16 | 不再请求，`YA_RUN_DONE`，`steps_out` 为真（模型的话可能没说完） |
| `max_result`：一个结果送回模型的字节 | 64 KB | 在字符边界截断，后面写明“截断了，原来 N 字节” |
| `max_history`：历史的总字节 | 1 MB | 不再请求，`YA_RUN_ERROR`（`YA_RUN_E_CONTEXT`）；压缩以后再做 |
| 一轮里的调用数 | `YA_LLM_TOOLS_MAX`（64） | 解码已经当协议错误 |

## R4 取消和所有权

- `ya_run_cancel`：取消正在进行的请求；之后到达的 `ya_run_tool_done`、`ya_run_answer` 都被忽略。最后报一次 `YA_RUN_DONE`（`cancelled`）。
- 每个运行最后恰好报一次 `YA_RUN_DONE` 或 `YA_RUN_ERROR`；之后程序 `ya_run_free`。调用的编号（`uint64_t`）在一个运行里不重复，对不上的回答、结果都忽略，不会落到别的调用上。
- 模型的请求经 `opts.start` / `opts.cancel`（默认 `ya_llm_start` / `ya_llm_cancel`）：单元测试换成按脚本回放的假模型。

## R5 测试

- 编解码：两种协议带工具、带调用、带结果的请求体，和期望的 JSON 比对；不带工具时和原来一样。
- 循环（假模型）：纯文字一轮结束；一次自动执行的调用后再答；审批允许、拒绝；不认识的工具、坏参数；`DENY`；轮数用完；结果截断；历史超限；取消后到达的结果被忽略；事件的顺序。
- 真实请求：以后接进程序时再用最便宜的模型跑，这一步不跑（它不进 ycode 的界面，也就没有档案可以选）。
