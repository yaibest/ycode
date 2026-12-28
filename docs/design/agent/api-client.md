# 模型 API 客户端：直连 OpenAI 等协议（AP1–AP12）

[设计总览](../README.md) · 下面一层：[os 网络层](../os/network.md)（本文依赖它的第 1 步） · 现在的使用方：[回复翻译](translation.md)、[发送前翻译](translation-send.md)

**状态**：2026-12-11 写，12-12 定（“要定的”六条都按建议）并做完；实现说明在 `docs/agents.md` 的“直连模型 API”、`docs/agents-accounts.md`、`docs/usage.md`。和下面不同的地方：

- 基于 Codex 的档案直连时**一律用 Chat Completions**，不按它的 `wire`（这台机器上三个档案都是 `responses`，但 MiniMax、OpenCode Go 都也给 Chat Completions；行不行由“测试直连”说）。Responses 仍不做。
- “测试直连”的结果不写进 `agents.json`，记在数据目录的 `direct.json`。
- “仅直连”的端点在 core 和界面里都是单独一张表（`yc_direct_*`、`M.direct`），开会话的几十处选择因此不用改。
- 写提交信息跟着翻译的 agent 选择走（文本任务共用一个设置）。
- 每个档案同时 4 个请求的上限没做：`core/net` 已经按主机限 6 个。

## 为什么

现在的“文本任务”（`core/agent/textjob.c`：翻译、发送前翻译）每次都要起一次 agent CLI：`claude -p`（先启动 Node，首字通常 1–3 s）或 `codex app-server`（握手、建临时线程）。供应商档案（MiniMax、OpenCodeGo 这类）也是套在 `codex app-server` 里跑的。这类活只要“一段提示词进去，一段文字出来”，不需要工具、会话、权限，起一个 coding agent 太重了：

- 慢：进程启动和 CLI 自己的初始化比模型首字还久；
- 贵：占 CLI 的并发和订阅额度；
- 选择少：只能用 Claude、Codex 协议的 agent，本机的 Ollama 和各家的免费模型用不上。

直接按模型 API 的协议发一个流式 HTTP 请求就够了。另外，这个客户端也是以后自研 agent 的基础（AP11），所以这一版的数据形状按那时的需要来定，但功能只做文本任务用到的。

## 范围

**做**：

- 三种协议里先做两种：OpenAI Chat Completions、Anthropic Messages（AP2）。
- 一个归一的请求和事件形状（AP4），协议的差别都在编解码里。
- 文本任务加一个 http 后端（AP8），现在的翻译、发送前翻译直接受益；写提交信息改走文本任务。
- 错误、重试、限流、上限（AP7），用量记进统计（AP9）。

**不做**：

- 不建线程、不经 `yc_driver`、不产生条目：这不是会话 agent。会话仍只由 CLI 驱动（CLAUDE.md 的方向不变）。
- **不借用 CLI 的订阅登录**。直连只用档案里的 API key，或者不要 key 的本机服务（Ollama、LM Studio）。订阅账号只能经 CLI 用，这条和“ycode 不碰 OAuth 凭据”一致。
- 不做 embeddings、图片生成、语音、batch。
- 这一版不做工具调用的执行、多轮对话管理、图片输入、提示缓存的控制（形状留好，见 AP11）。

## AP1 分层和文件

```
文本任务（agent/textjob.c）……以后：自研 agent
        │  只认 third_party/yagent/src/llm/llm.h
third_party/yagent/src/llm/
  llm.h            归一的请求、事件、错误（AP4）
  llm.c            执行：选协议、拼请求、经 core/net 发出、喂 SSE、出事件、重试（AP7）
  llm_chat.c       Chat Completions 的编码和解码（纯函数）
  llm_messages.c   Anthropic Messages 的编码和解码（纯函数）
  llm_quirks.c     各家的差别表（AP5 的“思考关不关”“max_tokens 叫什么”）：数据，不是分支
        │
third_party/ybase/src/os/（SSE 解析、宿主） → os/http_*（[os 网络层](../os/network.md)）
```

- 编解码是纯函数：喂一个 SSE 事件，吐零到多个归一事件。可以脱离网络做单元测试和 fuzz（`fuzz_llm`，一个 target 覆盖两种协议，第一个字节选协议）。
- 新目录 `third_party/yagent/src/llm/` 要登记进 `core_internal.h` 的文件表和 `CMakeLists.txt` 的 `YC_CORE`。

## AP2 协议，以及从档案怎么选

| 协议 | 路径 | 什么时候用 | 这一版 |
|---|---|---|---|
| Chat Completions | `POST {url}/chat/completions` | 档案基于 codex-cli 且 `wire` 是 chat；只用于直连的档案选了它；Ollama、LM Studio、OpenRouter、DeepSeek、硅基流动、智谱、Groq…… | 做，第一个 |
| Anthropic Messages | `POST {url}/v1/messages` | 档案基于 claude-code（它的 `url` 本来就是 Anthropic 形状的端点：MiniMax、Kimi、GLM、DeepSeek 的 anthropic 入口……） | 做，第二个 |
| OpenAI Responses | `POST {url}/responses` | 档案基于 codex-cli 且 `wire` 是 responses | 不做。这类档案在文本任务里不能选，并说明原因。12-28 定要做：第 31 批第 1 步，[协议层](../yagent/protocol.md) |

- 协议由档案推出来，不让用户再选一次。只用于直连的档案（“要定的”第 1 条）在添加时选协议。
- **有的端点只认 CLI**：OpenCode Go 会检查 Claude Code、Codex 自带的会话头，直接请求会报 `MissingSessionID`（`docs/testing.md`）。这类档案不能直连。供应商对话框加一个“测试直连”按钮：按档案的协议发一个最小请求（`max_tokens` 1），结果记在档案上（`direct: ok | refused | untested`）；被拒的在文本任务的选择里置灰，并写上服务端的原话。

## AP3 档案上要加的

`agents.json` 的档案（`docs/agents-accounts.md`）加几个字段：

| 字段 | 含义 |
|---|---|
| `api` | 只用于直连的档案才有：`chat` 或 `messages`。有它就不是会话 agent，不出现在新会话的 agent 列表里 |
| `allow_lan_http` | 允许局域网里的 http 地址（[网络层 N5](../os/network.md)，默认关） |
| `direct` | 上一次“测试直连”的结果和时间 |
| `headers` | 额外的、不保密的请求头（最多 8 个，比如 OpenRouter 的 `HTTP-Referer`）；保密的只有 key，仍然只在 `key` 里 |

- key 照旧只存 `agents.json`（0600）。发请求时作为 `secret` 头交给网络层，不进日志、错误文字、消息（网络层 N3、N5）。
- 认证头：Chat Completions 用 `Authorization: Bearer`；Messages 跟 Claude Code 用 `ANTHROPIC_AUTH_TOKEN` 时一样发 `Authorization: Bearer`，官方的 `api.anthropic.com` 改用 `x-api-key`。两者都带 `anthropic-version: 2023-06-01`。
- 不要 key 的本机服务：`key` 为空就不发认证头。
- 模型列表沿用已有的 `CMD_PROVIDER_MODELS`（`modellist.c` 已经认 `/v1/models` 和各家的形状）。

## AP4 归一的请求和事件

```c
/* third_party/yagent/src/llm/llm.h（草案） */
typedef struct {
    const char *profile;              /* 档案 id：url、key、协议、怪癖都从它来 */
    const char *model;
    const char *system;               /* 可空 */
    const ya_llm_msg *msgs; int nmsgs;   /* 这一版文本任务只用一条 user；形状允许多轮、assistant、tool（AP11） */
    int max_tokens;                   /* 必填；按 models.dev 的 limit.output 截 */
    int reasoning;                    /* YC_LLM_REASON_OFF / LOWEST / 等级名；文本任务用 OFF，关不掉用 LOWEST */
    float temperature;                /* < 0：不发 */
    int total_ms, idle_ms;            /* 必填，交给网络层 */
    size_t max_text;                  /* 输出文字的字节上限，到了就停并标“截断” */
} ya_llm_req;

enum {                                /* 事件，都在 loop 上回调 */
    YA_LLM_TEXT,                      /* 正文的一段 */
    YA_LLM_REASONING,                 /* 思考的一段（文本任务丢掉，只计数） */
    YA_LLM_TOOL_START, YA_LLM_TOOL_ARGS, YA_LLM_TOOL_END,   /* 工具调用：序号、id、名字、参数的一段（这一版只解析不执行） */
    YA_LLM_USAGE,                     /* 输入、输出、缓存读、缓存写、思考 token */
    YA_LLM_DONE,                      /* 结束原因：stop / length / tool / filter / other */
    YA_LLM_ERROR,                     /* 类别（AP7）+ 服务端的原话 */
};
uint64_t ya_llm_start(const ya_llm_req *r, ya_llm_fn fn, void *u);   /* 0：排不上 */
void     ya_llm_cancel(uint64_t id);                                   /* 之后不再回调 */
```

- 结束只有一种：`DONE` 或 `ERROR`，二选一，恰好一次。
- 文字一律按 UTF-8 的字符边界切（`yb_utf8_cut`）。服务端把一个字切在两个事件里时，编解码先留着那几个字节，凑齐了再交出去。

## AP5 Chat Completions

**请求**：`{model, messages:[{role:"system"},{role:"user"}], stream:true, stream_options:{include_usage:true}, max_tokens, temperature?}`，加上怪癖表给的字段（下面）。

**解码**（每个 `data:` 一个 JSON；`[DONE]` 结束）：

- `choices[0].delta.content` → `TEXT`；`delta.reasoning_content`（DeepSeek、硅基流动……）或 `delta.reasoning`（OpenRouter）→ `REASONING`。
- `delta.tool_calls[]`：按 `index` 归组，第一次见到带 `id` 和 `function.name` 的是 `TOOL_START`，之后 `function.arguments` 的片段是 `TOOL_ARGS`；`finish_reason` 到了，所有开着的都 `TOOL_END`。
- `finish_reason`：`stop`、`length`、`tool_calls`、`content_filter`，其余归 `other`。
- `usage` 在最后一个 chunk（那时 `choices` 是空数组），`prompt_tokens_details.cached_tokens`、`completion_tokens_details.reasoning_tokens` 有就取。
- 流中间来的 `{"error":{...}}` → `ERROR`。
- 服务端不理 `stream`、直接回一个完整 JSON 的（有的本地服务这样做）：按 `choices[0].message` 一次性出事件。
- 不认识的字段一律忽略。

**怪癖表**（`llm_quirks.c`，按主机，认不出就全用默认）：

| 差别 | 默认 | 例外（开工时逐家核实） |
|---|---|---|
| 输出上限的字段名 | `max_tokens` | OpenAI 官方的新模型要 `max_completion_tokens` |
| 关掉思考 | 表里没有的主机不发，思考的文字丢掉 | OpenAI 官方：这个模型最低的 `reasoning_effort`，按名字分 `none`、`minimal`、`low`，pro 和 chat 的不发（12-28 改，原来一律 `minimal`，gpt-5 之后的都不收）；OpenRouter 发 `low`；智谱 `thinking:{type:"disabled"}`，通义、硅基流动 `enable_thinking:false` |
| `stream_options` | 发 | 回 400 并提到它的：同一个档案记下“不认”，去掉它重发一次（只在收到第一个字节之前） |

**默认模型**：文本任务没指定模型时，在这个档案的模型里按 models.dev 的价格挑最便宜、且 `reasoning` 为假的；没有价格就沿用现在的 `cheap_name`（名字里带 mini、flash、haiku……）；都没有就用第一个。

## AP6 Anthropic Messages

**请求**：`{model, system, messages:[{role:"user", content}], max_tokens, stream:true}`。`max_tokens` 是必填的。关掉思考按模型的名字说（12-28 改，原来什么都不发）：4.8 和更早的不发 `thinking` 就是关；5 起的不发就是开，Opus 5、Sonnet 5、Haiku 5.5 要发 `thinking:{type:"disabled"}`，Sonnet 5.5 发 `{type:"between_tools"}`，其余的关不掉（写了 `disabled` 是 400），发最低的 `output_config:{effort:"low"}`。

**解码**（`event:` 加 `data:`）：

| 事件 | 处理 |
|---|---|
| `message_start` | `message.usage`：输入、缓存读、缓存写 |
| `content_block_start` | 块的类型：`text`、`thinking`、`tool_use`（`TOOL_START`：id、name）、其他忽略 |
| `content_block_delta` | `text_delta` → `TEXT`；`thinking_delta` → `REASONING`；`input_json_delta` → `TOOL_ARGS` |
| `content_block_stop` | `tool_use` 块 → `TOOL_END` |
| `message_delta` | `delta.stop_reason`（`end_turn` / `stop_sequence` → stop，`max_tokens` → length，`tool_use` → tool，`refusal` → filter），`usage.output_tokens` |
| `message_stop` | `USAGE`，然后 `DONE` |
| `ping` | 忽略（网络层的空闲计时照样被它刷新） |
| `error` | `ERROR`，带 `error.type` 和 `message` |

## AP7 错误、重试、上限

| 情况 | 类别 | 重试 |
|---|---|---|
| 网络层的 `DNS`、`CONNECT`、`TIMEOUT`（还没收到第一个字节） | 网络 | 最多 2 次，网络层的退避 |
| 401、403 | key 无效或没权限 | 不重试 |
| 404，或错误体说模型不存在 | 模型不存在 | 不重试 |
| 400 | 请求被拒（附原话） | 只有 AP5 的 `stream_options` 那一种重发一次 |
| 429 | 限流 | 按 `Retry-After`（秒或日期），最多等 30 s、2 次；更久就失败，原话里有额度说明 |
| 500、502、503、529（过载） | 服务端出错 | 最多 2 次 |
| 收到第一个字节之后的任何失败 | 按上面分类 | **不重试**：重发会重复输出、重复计费，交给调用方（翻译界面上就是“重试”按钮） |

- 服务端的错误文字（OpenAI 的 `error.message`、Anthropic 的 `error.message`）按原话交给界面（CLAUDE.md：外部程序的原话照原样传），截到 500 字节（字符边界）。
- 上限（常量，到了怎么办写在旁边）：
  - 一个 SSE 事件 1 MB（网络层，超了结束这个流）；
  - 输出文字 `max_text`（到了就取消请求，结果标“截断”）；
  - 一个工具调用的参数 1 MB；
  - 同时开着的工具调用 64 个；
  - 每个档案同时 4 个请求，多的在 `core/llm` 里排队，队列 32 条，再多拒绝。
- 编解码遇到不是 JSON 的 `data:`：跳过并计数；连续 16 个都坏就当协议错误。

## AP8 接进文本任务

- `textjob.c` 加第三种后端 `TJ_HTTP`，接口 `yc_textjob_start` / `yc_textjob_fn` 不变，翻译和发送前翻译的代码不用改。
- `is_text_agent` 放宽：Claude 协议、Codex 协议的 CLI（照旧），加上能直连的档案（有 `url`，协议是 chat 或 messages，`direct` 不是 refused），加上只用于直连的档案。
- 设置里“翻译用的 agent”列表按组显示：CLI / 供应商（直连）。选了直连档案时，“思考层级”一项隐藏（文本任务总是关掉思考，见 AP5）。
- 选择列表里每一项写明文字会发到哪里（供应商名加主机），因为翻译的内容会离开本机。
- 默认选择见“要定的”第 2 条。
- **写提交信息**（`git/jobs.c` 的 `message_writer`，现在在池上同步跑 CLI）改走文本任务，于是也能用直连。不需要流式，等 `DONE` 一次性取文字。
- 以后可以接上的（各自另行设计，不在这一版）：AI 起会话标题（12-07 定“暂不做”，有了直连成本很低，可以重新考虑）、worktree 和分支起名、bot 的简单问答。

## AP9 用量

直连的请求不在任何 CLI 的日志里，用量统计扫不到。`USAGE` 事件到了以后，`core/llm` 往 `usage.db` 记一条（来源 `ycode`，维度：档案、供应商、模型；费用按 models.dev 的价格算）。和 CLI 日志共用同一套 `hourly` 汇总和去重（键是请求的 id）。统计页的来源筛选里多一个“YCode 直连”。见“要定的”第 3 条。

## AP10 隐私和安全

- 文字会发给用户自己选的第三方供应商。设置里写明是哪一家、哪个主机；没选过的不会自动用直连（“要定的”第 2 条）。
- key 只在 `agents.json` 和发出去的那个请求头里（网络层负责不记日志）。“测试直连”的结果只记成功或失败，以及服务端原话里截出的 200 字节，不记请求和响应的全文。
- 模型的输出只在界面上显示（译文、提交信息的草稿），不执行任何东西。这一版即使模型回了工具调用，也只解析、计数、丢掉。

## AP11 以后的自研 agent 还要加什么

**12-28：整套设计写完了，见[自研 agent 库](../yagent/library.md)（第 31 批）。** 下面是当时留的口子。

这一版刻意不做，但上面的形状要能直接接上：

- 工具调用循环：执行工具、把结果作为 `tool` 消息送回去、权限审批。归一事件里已有 `TOOL_*`，消息形状里已有 `tool` 角色。
- 多轮历史和上下文管理：计 token、压缩、截断。
- 图片输入：消息内容改成多段（文字段、图片段）。
- 提示缓存：Anthropic 的 `cache_control`，OpenAI 是自动的。用量里已经有缓存读、缓存写。
- Responses 协议：有状态、思考条目要回传。
- 结构化输出（JSON schema），给起名这类需要固定格式的任务用。

做 agent 时，这些各是一份设计；`core/llm` 只负责“一次请求、一串事件”，循环在它上面。第一份（工具调用循环和审批）已经做了：[agent-loop.md](agent-loop.md)，YAgent 的 `run/`（2026-12-21）。

## AP12 测试

- **录下来的样本**：每家的真实流式响应各录几份（正常、长文本、思考、工具调用、中途出错、限流），脱敏后放进 `tests/fixtures/llm/<协议>/<供应商>-<情况>.sse`。单元测试把它们喂进编解码，比对归一事件。来源至少有：OpenAI、DeepSeek、OpenRouter、智谱、MiniMax、Ollama（chat）；Anthropic、MiniMax、Kimi（messages）。
- **fuzz**：`fuzz_llm`，语料从上面的样本来。
- **假服务**：`tests/mock_api.py` 加 `/v1/chat/completions` 和 `/v1/messages`，按请求里的标记回放某份样本，也能模拟 429（带 `Retry-After`）、500、中途断开、不理 `stream`、`stream_options` 报 400。
- **自测**：翻译用一个只用于直连、指向假服务的档案跑一遍（流式显示、停止、出错重试）；“测试直连”按钮的成功和被拒两种情况。
- **真实请求**：改到协议代码后，用一个真实的便宜模型各跑一次两种协议（和 CLAUDE.md 对真实 agent 的要求一样：最便宜的模型、思考关掉）。

## 步骤

| 步 | 内容 | 依赖 | 做到什么算完 |
|---|---|---|---|
| 1 | `third_party/yagent/src/llm/` 的请求、事件、Chat Completions 编解码，样本和单元测试，`fuzz_llm` | 网络层第 1 步 | 样本全部比对通过，fuzz 跑 60 s 不崩 |
| 2 | 文本任务的 `TJ_HTTP` 后端，档案的 `direct` 和“测试直连”，设置里能选直连档案 | 第 1 步 | 自测翻译走假服务；macOS 上用真实的便宜模型翻译一次 |
| 3 | Anthropic Messages 编解码 | 第 1 步 | 同第 1 步；用一个基于 claude-code 的档案真实翻译一次 |
| 4 | 只用于直连的档案（如果“要定的”第 1 条同意）：供应商对话框里的入口、协议选择 | 第 2 步 | 能加一个本机 Ollama 档案并用它翻译 |
| 5 | 用量记进 `usage.db`（如果第 3 条同意） | 第 2 步 | 统计页能看到直连的请求和费用 |
| 6 | 写提交信息改走文本任务 | 第 2 步 | 原来的自测通过；直连档案也能写 |

第 3、4、5、6 步互不依赖。

## 要定的

1. **要不要“只用于直连”的档案？** 也就是一个供应商档案不挂在任何 CLI 上，只出现在文本任务的选择里，不能用来开会话。建议要：免费模型、本机 Ollama 主要就是这样用的；否则用户得先把它挂在 codex-cli 上，而它根本不该当 coding agent。
2. **没选过时，文本任务默认用什么？** 建议：仍然用现在的规则（Claude CLI，再到其他已安装的 CLI），不自动换成直连，因为直连会把文字发给第三方，应该由用户自己选；第一次有能直连的档案时，在翻译设置旁提示一次“可以改用某某（更快）”。
3. **直连的用量记进统计吗？** 建议记，来源写“YCode 直连”。
4. **协议这一版只做 Chat Completions 和 Anthropic Messages，Responses 推后。** 基于 codex-cli、`wire` 是 responses 的档案暂时不能直连。
5. **新目录 `third_party/yagent/src/llm/`。**
6. **写提交信息改走文本任务**（AP8）。
