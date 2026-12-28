# 协议层：一份历史，三个协议

[设计总览](../README.md) · 计划：[第 31 批](../../plans/31-yagent.md) 第 1 步 · 同组：[总览](library.md)（AL1–AL7）、[循环](loop.md)（LP1–LP12）、[外挂](extend.md)（EX1–EX8） · 建在上面的：[模型 API 客户端](../agent/api-client.md)（AP1–AP12，范围、隐私、网络那几条照旧）、[os 网络层](../os/network.md)

**状态**：2026-12-28 写成设计，没有开工。MP1–MP6、MP8–MP13 写过原型并和 pi 对跑过（AL6）；MP7 和 MP14 只有设计。

协议的难处不在收发一次，在**接着聊**：同一份历史，要能原样交回给写它的模型，也要能换一个模型继续。所以先定消息的形状，三个协议都从它编出去、读回来。

- Chat：OpenAI Chat Completions，和所有照它做的服务器。
- Messages：Anthropic Messages。
- Responses：OpenAI Responses。

## MP1 消息的形状

历史是一条条消息，消息是一块块内容。它不是任何一家的样子。

```c
typedef struct { const char *p; size_t n; } ya_str;   /* p 为空：没有，和空字符串不同 */

typedef struct {
    int kind;        /* 文字、图片、思考、调用 */
    unsigned flags;  /* 思考被隐去了；参数不是合法的 JSON */
    ya_str text;     /* 文字、思考的字；调用的参数（模型写的 JSON 原文）；图片的 base64 */
    ya_str name;     /* 工具名；图片的类型 */
    ya_str id;       /* 调用的 id，供应商给的 */
    ya_str echo;     /* 供应商要求原样带回去的东西（MP2） */
} ya_part;

/* in 不含缓存，所以一份提示词是 in + cache_read + cache_write；reasoning 是 out 的一部分（MP12） */
typedef struct { int64_t in, out, cache_read, cache_write, cache_write_1h, reasoning; double usd; } ya_usage;

typedef struct {
    int role;                          /* 系统、你、助手、工具结果 */
    ya_part *parts; int nparts;
    int64_t at;
    /* 助手：谁写的，怎么结束的 */
    int api; ya_str provider, model;   /* 三样都相同，echo 才能发回去 */
    ya_str response_id;
    int stop; ya_str why;              /* 归一的停止原因；对方的原话 */
    ya_usage usage;
    /* 工具结果 */
    ya_str call_id, tool; bool error;
    ya_str details;                    /* 只给界面看的 JSON（差异、退出码），任何模型都看不到 */
    /* 系统：改提示词的哪一段，加了、撤了哪些工具 */
    ya_str section, tools_added, tools_removed;
} ya_msg;
```

- 停止原因：说完、要调用、长度到了、上下文满了、暂停、被拒绝、你停的、出错。不认识的当出错，留着原话。
- 一条消息是一整块内存，做好以后不再改。流来的时候用一个构造器往里加。

## MP2 要原样带回去的：echo

| 协议 | echo 里装什么 | 不带会怎样 |
|---|---|---|
| Messages | 思考的签名；被隐去的思考的密文 | 工具循环里要求发回，缺了是 400 |
| Responses | 整个思考条目（含密文）；消息和调用的条目 id、`phase`、`namespace` | 前面想过的都丢了，重新想，重新收费 |
| Chat | 思考从哪个字段来的（`reasoning_content`、`reasoning`、`reasoning_text`）；OpenRouter 的 `reasoning_details`；调用里不认识的字段（Gemini 的思考签名在这里） | DeepSeek、GLM、Kimi、MiniMax 都要求带工具时发回 |

- 只有编解码器读写它。别处只存、只传，不解释。
- 只发回给写它的那个模型：协议、供应商、模型三样都相同。别的一律不带（MP9）。
- Chat 的思考多数放回原来的字段。OpenCode Go 例外：来的时候叫 `reasoning`，要还的时候叫 `reasoning_content`。
- 服务器不收：见 MP11。

## MP3 五条规则

编码时守住，测试和 fuzz 也拿它们当断言。

1. **只追加，不改旧的。** 改了前面，缓存作废。新的 Claude 还会核对思考和前文：提示词、工具、前面的消息变过，带着旧思考的请求就是 400，而且以后次次 400。所以对这些模型，每个请求都写明“对不上的思考就丢掉”（`thinking.block_binding.prefix_mismatch_behavior: "drop_block"`，要带 beta 头 `thinking-binding-controls-2026-08-01`）。
2. **换提示词、换工具也是历史里的一条。** 编码时折叠成最新的样子。以后要用各家“对话中途改”的新写法，历史不用变。
3. **失败的、被拒绝的回复不进后面的请求。** 你停掉的那条只带已经说出来的文字，末尾注明是被停下的；思考和没执行的调用不带。
4. **一问一答对得上。** 没答的调用补一句“没有结果”，没主的结果丢掉。三家都会拒收对不上的历史。
5. **没有工具名的调用是协议错误**，这次回复重来。留着它，以后每个请求都会被拒。

## MP4 三个协议各要什么

| | Chat | Messages | Responses |
|---|---|---|---|
| 提示词 | 第一条消息；OpenAI 的会思考的模型用 `developer`，别的用 `system` | `system` | `input` 的第一条。不放 `instructions`：GPT-6.2 起那里次次按没命中缓存收费 |
| 工具结果 | 一个结果一条，只能是文字；图片另起一条你的消息 | 一轮的结果放进同一条，失败的写 `is_error` | 一个结果一条，可以带图 |
| 开关思考 | 各家写法不同（MP8） | 新的给档位，旧的给 token 预算 | 给档位，同时要密文（`include`） |
| 缓存 | 多数自动；OpenAI 给一个键；OpenRouter 上的 Claude 打标记 | 自己打标记，最多 4 个，我们用 3 个（MP10） | 给一个键；GPT-5.6 起换成 `prompt_cache_options` |
| 会话的头 | 看服务器，不看协议：`x-session-id`（OpenRouter）、`x-session-affinity`（Fireworks、Baseten）、`x-opencode-session`（OpenCode，必须有） | 同左 | 同左；另加 `x-client-request-id`，OpenAI 再加 `session-id` |
| 必须写明 | `stream_options` 才给用量 | `anthropic-version: 2023-06-01`；`max_tokens` | `store: false`；工具的 `strict: false`，不写的话可选参数都变成必填 |
| 怎样算说完 | 有停止原因；有的服务器从来不给，表里记着 | `message_stop` | `response.completed` 或 `response.incomplete`；没有就是断了 |
| 会被拒的 | 见 MP5 | 空的文字块；第一条不是你的；工具参数说明的顶层有不认识的词 | 输出上限小于 16 |

`anthropic-version` 先不换成 `2026-10-21`：它一律不收 `temperature` 这几项，别家照 Anthropic 做的服务器也未必认得它。

## MP5 解码：真实的服务器怎么写错

| 服务器做的 | 我们 |
|---|---|
| 几个调用都编成 0 号；不给序号；几个调用用同一个 id；一个调用的 id 中途换了；每一段都重写一遍 id 和名字 | 看三样：序号、id、上一个调用的 JSON 收完没有。收完以后又来名字，就是下一个调用；没收完时，名字换了而且序号或 id 也换了，才算另一个 |
| 说“说完了”，却有调用；说“要调用”，却一个都没有 | 只看有没有调用 |
| 最后把整个调用再说一遍 | 忽略 |
| 不理 `stream`，整段给 | 照样读 |
| 参数里有裸的换行、制表符、不存在的转义 | 补成合法的 JSON；补不好就标记“参数坏了”，由循环告诉模型 |
| 一个字符的代理对被切在两个事件里 | 留着前一半，等后一半 |
| Responses 里条目没有序号（llama.cpp） | 用条目的 id 认 |
| 密文只在最后一个事件里（Azure） | 从最后那个事件里补 |
| 一个调用的参数在块开头就整个给了 | 照收 |
| 说完了，但什么都没有（OpenRouter 上的 Gemini） | 当服务器出错，重试 |

- Responses 的条目以结束时那一版为准，前面一段段来的给它让路。
- 连续 16 个事件不是 JSON，算协议错误。
- 不认识的事件和字段忽略。

## MP6 各家的差异是一张表

编解码器只看这张表（`ya_compat`），不认识任何供应商的名字。加一家，是表里加一行。

| 组 | 项 |
|---|---|
| 思考 | 写法（MP8）；能不能关、怎么关 |
| Chat | 输出上限叫什么；提示词的角色；`stream_options` 收不收；给不给停止原因；思考放回哪个字段；每条助手消息必须带 `reasoning_content`；只有调用时 `content` 写空还是 null；工具结果后面不能直接跟你的话；历史里有调用就必须给 `tools`；结果要带工具名；`tool_stream`；收不收缓存标记 |
| Messages | key 放在哪个头；没有签名的思考收不收；工具上能不能打缓存标记；`eager_input_streaming` 收不收；思考和前文绑不绑定 |
| Responses | 收不收输出上限；缓存的写法 |
| 都有 | 收不收 `temperature`；要不要写 `store: false`；认不认 `strict`；有没有长缓存；会话靠什么回到同一台机器 |

按这个顺序填，后面的盖前面的：

1. 协议的默认；
2. models.dev；
3. 一张内置的小表，写 models.dev 没有的（按主机和模型名）；
4. 你在档案里填的；
5. 运行中学到的：服务器说不认识某个字段，就关掉它再发一次。记在内存里，按档案和模型；程序重开后再学一次。

原型的表有 26 项，用它写得清 pi 目录里走这三个协议的 1327 个模型。其中 5 项没有模型用，正式做时只留有服务器在用的。

## MP7 协议和地址跟着模型走

同一个 key 下面，模型可以走不同的协议、不同的地址。OpenCode Go 就是：54 个模型里 36 个走 Chat，9 个走 Responses，7 个走 Messages（地址也不同），还有 2 个只有 Google 的协议，用不了。

- models.dev 在供应商和每个模型上都写着 `npm`（用哪个包）和 `api`（地址），模型上的优先；`shape` 是 `responses` 的走 Responses：

  | `npm` | 协议 |
  |---|---|
  | `@ai-sdk/openai-compatible`，以及 OpenRouter、Together、DeepInfra、Groq、Cerebras、xAI 各自的包 | Chat |
  | `@ai-sdk/openai` | Responses |
  | `@ai-sdk/anthropic` | Messages |
  | Google、Bedrock、Azure、Mistral、Cohere 自己的 | 不支持，选模型时说明 |

- 还从 models.dev 读：思考的档位（`reasoning_options`）、思考的字段（`interleaved.field`）、能不能看图、窗口、输出上限、收不收 `temperature`、价格。
- **档案**：现在的一个 `url` 照旧。多一个可选的 `urls`，写每个协议的地址；`api` 可以是 `chat`、`messages`、`responses`，写了就不看 models.dev。
- 定协议的顺序：档案的 `api` → models.dev 这个模型的 → models.dev 这个供应商的 → 档案基于哪个 CLI（Claude Code 是 Messages，Codex 看 `wire`）→ Chat。`wire` 排在后面：它写的是 Codex 用什么，Codex 只会说 Responses，同一个地址上别的模型未必。
- 定地址的顺序：档案 `urls` 里这个协议的 → models.dev 这个模型的 → 档案的 `url`。**models.dev 给的地址，主机和档案的 `url` 相同才用**：key 会跟着请求发过去，不能让一份网上下载的表决定它去哪儿。主机不同就请你自己填。
- **表要先改。** 现在只留前 6000 个模型，文件超过 8 MB 就整个不读。12-28 的文件是 7.4 MB、10 344 个能对话的模型（画图、语音、向量这些另有 420 个，不收）：后面 4344 个被丢掉，139 家供应商一个都没留下，智谱、Moonshot 就在里面。改成能放 3 万个、32 MB；一个模型现在固定占 520 字节，字符串改放进一整块内存，留得更多，内存反而更少。

## MP8 思考档位

关、极低、低、中、高、很高、最高。每个模型在表里写自己有哪几档，每档发什么词。

- 没有你选的那一档：用往上最近的一档，没有就往下找。
- 选了“关”而它关不掉：用最低的一档，界面上照实说。
- 你没选：什么都不发，由服务器定。

| 写法 | 谁 |
|---|---|
| `reasoning_effort` | OpenAI 的 Chat，和多数照它做的 |
| `thinking: {type}`，有档位再加 `reasoning_effort` | DeepSeek、Kimi |
| 同上，加 `clear_thinking: false` | GLM |
| `enable_thinking` | 通义、硅基流动 |
| `reasoning: {effort}` | OpenRouter |
| `reasoning: {enabled}` | Together |
| `chat_template_kwargs` | vLLM、SGLang |
| `chat_template_args` | Baseten |
| `reasoning: {effort, summary}` | Responses |
| `thinking: {type: "adaptive"}` 加 `output_config.effort` | Claude 4.6 起 |
| `thinking: {type: "enabled", budget_tokens}` | 更早的 Claude。旧模型要在两次调用之间思考，还要 beta 头 |

关掉 Claude 的思考有四种（12-28 已按这个改了文本任务）：4.x 不写 `thinking` 就是关；Opus 5、Sonnet 5、Haiku 5.5 写 `disabled`，只在档位是“高”或更低时收；Sonnet 5.5 写 `between_tools`；Fable 5.x、Opus 5.5 和 5.6、Sonnet 5.6 关不掉。所以“怎么关”是表里的一项，不只是“能不能关”。

## MP9 换模型接着聊

- 文字、调用、结果都留下；思考和 echo 去掉。换回来时，它自己写的那几条仍然带着 echo。
- 调用的 id 洗成对方收的样子（Chat 40 个字符，另外两家 64 个，只有字母、数字、`_`、`-`），并且整段对话里不重：几家服务器各编各的，会撞上；两个很长的 id 只差末尾，截短了也会撞上。
- 对方看不见图：图换成一句说明。
- 新模型的窗口更小：先压缩再发（LP9）。
- 要紧的是缓存从头算。界面在换之前说一声，不拦。

## MP10 缓存

- 提示词里不写日期，不写会变的状态。
- 工具和思考档位只在你真的改了的时候才变：Anthropic 那里，改工具让整个缓存作废，改档位让消息部分作废。
- 不在原地删旧的工具结果。要省，就整个压缩一次（LP9）。
- Messages 打三个标记：提示词、最后一个工具、最后一条消息。
- 默认是短缓存。长缓存（Anthropic 一小时；OpenAI 一天，GPT-5.6 起是 30 分钟）只在调用方要的时候用：Anthropic 写它是输入价的两倍，短的是 1.25 倍。
- 一个会话一个固定的名字，用作键和会话头。是随机的，不带路径和标题。

## MP11 出错了怎么办

`ya_err_class(状态码, 原话)` 查一张表：先看原话，说不清再看状态码。各家说“满了”的方式有近 30 种，加一种是加一行。

| 类 | 怎么办 |
|---|---|
| 断网、服务器忙、限流、流断了一半 | 等 2、4、8 秒再试，共 3 次。服务器说等多久就等多久；超过 60 秒不等，停下来告诉你 |
| 上下文满了 | 压缩，再试一次（LP9）。也有不报错的：停止原因是它，或者用量已经超过窗口 |
| 发回去的思考被拒 | 去掉全部思考和 echo 再发一次。成了就在历史里记一条，这之前的 echo 以后都不发，免得次次先被拒 |
| 要的输出比窗口剩下的还多 | 不等它报错，发之前先截短，留 15% 的余量：OpenRouter 数输入会比厂商多数一成多 |
| 不认识某个字段 | 关掉它再发一次，记住（MP6） |
| 额度用完、key 不对、没有这个模型、请求不合法 | 停下，把原话给你看，最多 500 字节 |

- 已经来了一半再断：循环会重来，来过的部分从界面上撤掉，不进历史。文本任务不重来（重复输出、重复收费），由你点“重试”。
- 错误的原话不进提示词，也不进历史。

## MP12 用量和费用

- 三家的算法不同：OpenAI 把缓存算在输入里，Anthropic 单列。存进来统一成 `in` 不含缓存。
- Chat 的缓存用量有三种字段：`prompt_tokens_details.cached_tokens`、`prompt_cache_hit_tokens`、`cached_tokens`。
- 服务器没给用量：按字节估，标明是估的。
- 费用按 models.dev 的价格算，写缓存分短和长；分段计价照旧（[用量](../product/usage.md)）。
- 会改变现有的数：今天直连只记输入和输出，OpenAI 协议把缓存按全价算进输入，Anthropic 协议的缓存完全没记。以后都照 `usage.db` 已有的几列分开记，前者的费用会变低，后者会变高。

## MP13 接口和上限

```c
/* 纯函数：不碰网络和时钟 */
typedef struct {
    const ya_model *model;             /* 协议、供应商、id、地址、key、档案的额外头和局域网开关、窗口、档位、MP6 的表 */
    const ya_msg *const *msgs; int nmsgs;
    int effort, max_tokens;            /* 没说就不发 */
    float temperature;
    const char *session; int cache;    /* 会话的名字；不要、短、长 */
    bool replay_plain;                 /* 不带思考和 echo */
} ya_ask;
char *ya_encode(const ya_ask *a, size_t *n);
void ya_headers(const ya_ask *a, void (*fn)(void *u, const char *name, const char *value), void *u);
int ya_max_out(const ya_model *m, int input);
int ya_err_class(int status, const char *text);

ya_dec *ya_dec_new(const ya_model *m, ya_ev_fn fn, void *u);
void ya_dec_event(ya_dec *d, const char *name, const char *data, size_t n);
void ya_dec_end(ya_dec *d);
ya_msgb *ya_dec_msg(ya_dec *d);

/* 在 loop 上：发出去，重试，读回来。事件里一段段的只给界面看，最后那条消息才算数 */
typedef struct { int total_ms, idle_ms; size_t max_text; bool redo; uint64_t owner; } ya_ask_opts;   /* redo：来过字以后断了也重来 */
uint64_t ya_ask_start(const ya_ask *a, const ya_ask_opts *o, ya_ev_fn fn, void *u);
void ya_ask_stop(uint64_t id);
```

- 结束只有一次：说完，或者出错。中间可以有“这一次不算，几秒后重来”，界面撤掉来过的部分。
- key 只作为保密的头交给网络层，不进日志、消息、错误的文字。

| 上限 | 数 | 到了 |
|---|---|---|
| 一个 SSE 事件 | 1 MB；Responses 8 MB（它最后一个事件把整个回复再说一遍） | 协议错误 |
| 一个回复里的块 | 128 | 协议错误 |
| 一个调用的参数 | 1 MB | 协议错误 |
| 一个回复的全部内容 | 16 MB | 协议错误 |
| 一个请求 | 32 MB（Anthropic 的上限） | 不发，当作上下文满了 |
| 工具 | 128 个，说明和参数共 512 KB | 多的不给模型，告诉你是哪几个 |
| 时间 | 一个回复 30 分钟，5 分钟没有一个字节就算断 | 断网那一类 |

**不是 UTF-8 的字节**换成 U+FFFD，照样发。文件内容、命令输出、差异里什么都可能有，编码器不能因为一个字节就停；今天的两个编码器在这里 `abort()`。

## MP14 文本任务换过来

- `src/core/agent/textjob.c` 的 `ask_direct` 和 `on_llm` 改用 `ya_ask_start`，`redo` 关着。翻译、写提交信息、起名的行为不变。
- `src/core/agent/direct.c` 的“测试直连”按模型的协议发。一个档案有几个协议就各测一次，`direct.json` 按协议记。
- OpenCode Go 现在直连被拒，照它的原话，缺的是 `x-opencode-session`；补上通不通，1b 真发一次才知道。它的说明写着是给编程 agent 用的，要带自己的 User-Agent（网络层已经是 `ycode/<版本>`）和每个会话固定的 id。会话没有问题；翻译这类文本任务用不用它，由用户定。
- `agents.c` 的 `yc_direct_api` 改成 MP7 的顺序。基于 Codex 的档案不再“一律用 Chat”：models.dev 查得到的按它，查不到的按 `wire`，测不通再试 Chat。
- 旧的 `ya_llm_*` 编解码和 `llm_quirks.c` 删掉，它的怪癖表并进 MP6 的内置小表。
- 用量照旧记进 `usage.db`，口径按 MP12。

## 怎么测

AL6 的那些之外：

- 每个协议：录下来的流，和期望的消息比；消息再编回去，和期望的请求比。
- MP5 的每一行一个例子，MP11 的每一类一组原话。
- 三个协议两两互换一轮，带图、带失败的结果、带没答的调用。
- fuzz：`fuzz_dec`（三个协议，第一个字节选）、`fuzz_encode`（随机的历史，断言是合法的 JSON，而且 MP3 守住）。
- 假服务器：断在一半、429 带 `Retry-After`、说“满了”、拒掉思考、不认识一个字段。
- 真发：每个协议一个最便宜的模型，一问一答、一次工具调用、再接一句，看第二次请求命中了缓存没有（提示词要在 4096 token 以上，太短的服务器不缓存）。

## 不做的

- 各家“对话中途换工具、换档位”的新写法（改动时不毁缓存）：历史里已经记着，以后加。
- 强制它用某个工具：新的 Claude 不收。
- 结构化输出、服务器端的工具、文件接口、批处理。
