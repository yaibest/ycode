# 用量统计和套餐额度（Q1–Q14）

[设计总览](../README.md) · 计划：[第 13 批](../../plans/13-usage.md) · 调研：[`research/ycode-用量与额度设计.html`](../../../research/ycode-用量与额度设计.html)

2026-12-08 定。**进度**：第 1 步（统计的索引，Q1–Q6 的 core 部分）、第 2 步（统计的界面，Q10 的统计部分）、第 3 步（API 和中转的额度，Q8、Q9；对话框里的设置挪到第 5 步）、第 4 步（CLI 自己报的额度，Q7）、第 5 步（agy 和 OpenCode 的统计、火山的签名、new-api 的用户余额、对话框里的额度设置；OpenCode 2 的额度没做）12-09 做完，实现说明和与设计不同的地方在 [`docs/usage.md`](../../usage.md)。

现在的“用量”（设置 › 用量，F11）只是额度的被动快照：要在 ycode 里跑过一轮才有，只认 Claude 和 Codex，API key 和中转的档案永远“未报告”，也没有余额。会话里的 token（J54 的 `spent`）只有总数，没有时间、也没有按模型拆开。这一篇把它换成两件互相独立的东西：

- **用量统计**：历史上花了多少 token、用的什么模型、缓存率多少、按 API 价折算多少钱。数据来自本机各 CLI 自己写的会话日志：ycode 启动的会话和用户在终端里跑的会话一起算。
- **额度**：现在套餐窗口还剩多少、账户余额多少。core 主动去查，不再等会话回报：CLI 自己能报的问 CLI，API 供应商和中转用 ycode 已经保存的 key 去查。

两者的来源、刷新方式、出错方式都不一样，core 里是两个模块，界面上是同一个“用量”页里的两个分段。

## 定下来的（12-08，用户）

| 问题 | 定的 | 在哪 |
|---|---|---|
| 统计哪些会话 | 本机所有会话，不只 ycode 启动的；按日、周、月、年和自定义范围；热力图；按模型统计；总量用 K / M / B；缓存率 | Q1–Q6、Q12 |
| 额度覆盖哪些 | 登录的 CLI 账号，以及在 ycode 里加的供应商和中转；中转预设常见的几家（GLM、MiniMax、千问、火山、sub2api 订阅和按量、one-api / new-api） | Q7–Q11 |
| 订阅额度怎么拿 | **一律由 CLI 自己报**（控制请求、斜杠命令、子命令）；CLI 不报的，只在用户另给了独立 key 时用 key 查。**不读任何 CLI 的登录凭据**，所以 CLAUDE.md 的“不碰 OAuth 凭据”不用改 | Q7 |
| Gemini CLI | Google 已不再发展它，由 Antigravity（agy）取代。不做它的额度和日志统计 | Q2、Q7 |

## Q1 两个模块

```
core/usage/                                        额度：core/usage/quota*.c
  scan.c     发现日志根目录、游标、分批          ┌─ CLI 报的：claude get_usage、codex app-server、
  parse_*.c  各格式的解析（纯函数，有 fuzz）      │  agy /usage、omp usage（子进程，IO 车道）
  rollup.c   去重、按小时汇总、查询              ├─ API 查的：各预设的接口、中转探测、自定义映射
  price.c    价格（models.dev）和费用            │  （curl -K，NET 车道）
  usage_db.c usage.db 的打开、迁移、写           └─ 会话里报的：yc_ev_limits（已有），并进同一份
        │                                                │
        └──► RK_USAGE / RK_USAGE_HEAT                   └──► RK_QUOTA（替代 RK_AGENTOPTS 的 limits:<agent>）
```

- 新子目录 `core/usage/`，文件表登记在 `core_internal.h`，CMake 的 `YC_CORE` 列表加上。解析器是纯函数（输入字节，输出记录），不碰线程和文件，fuzz target 直接喂它们。
- ycode 自己记的 `spent`（J54）**不进统计**：同一个请求日志里已经有一份，再加就是重复。`spent` 继续用在会话标题栏、派活卡片和报告里，它和统计页的数字可以不一样（范围不同），不强求对齐。

## Q2 统计的数据源

| 来源 | 根目录（按档案的 home 各找一遍，真实路径去重） | 记录 | 批 |
|---|---|---|---|
| Claude Code | `$CLAUDE_CONFIG_DIR`（逗号分隔可以多个）、`~/.claude`、`~/.config/claude` 下的 `projects/**/*.jsonl`，含 `subagents/` | `type:"assistant"` 行的 `message.usage`、`message.model`、`message.id`、`requestId`、`timestamp`、`sessionId`、`cwd`、`isSidechain` | 13-1 |
| Codex | `${CODEX_HOME:-~/.codex}/{sessions,archived_sessions}/**/*.jsonl` 和 `*.jsonl.zst` | `session_meta`（id、cwd、fork 来源）、`turn_context.model`、`event_msg/token_count` 的 `last_token_usage` / `total_token_usage` | 13-1 |
| omp | `~/.omp/agent/sessions/**/*.jsonl`（`--profile` 的另算一个根）；pi 是 `~/.pi/agent/sessions` | `type:"message"`、assistant 的 `usage{input,output,cacheRead,cacheWrite,cost.total}`、`provider`、`model` | 13-1 |
| Antigravity（agy） | `~/.gemini/antigravity-cli/conversations/*.db`，一个会话一个 SQLite | `gen_metadata(idx, data)` 每次生成一行，`data` 是 protobuf（实测有模型名、`request_id`、`trajectory_id`）；token 字段按字段号解 | 13-5 |
| OpenCode | `$XDG_DATA_HOME/opencode/opencode.db` 的 `message` 表；旧版 `storage/message/**.json` | `data.tokens{input,output,reasoning,cache{read,write}}`、`modelID`、`providerID`、`cost`、`time.created` | 13-5 |
| Qwen Code、Kimi CLI、Amp | 见 ccusage 的适配器说明 | 本机没装，有人用再做 | 不排期 |
| Gemini CLI | — | 被 agy 取代 | 不做 |
| Cursor | `~/.cursor/chats/**/store.db` | 找不到 token 字段 | 不做 |

本机规模（2026-12-08）：Claude 2.8 GB / 418 个文件，Codex 1.1 GB / 76 个 `.jsonl` 加 **2509 个 `.jsonl.zst`**，omp 9.7 GB / 2307 个，agy 303 MB / 76 个库，OpenCode 1.1 GB。**一共约 15 GB，所以必须增量（Q3）。**

- 读外部的 SQLite（agy、OpenCode）一律只读打开（`SQLITE_OPEN_READONLY`，`immutable` 不用，因为它们可能正在写），busy 时这次跳过、下次再来。
- `.zst` 要解压：vendored zstd 的**只解压部分**（`zstddeclib.c`，BSD 和 GPLv2 双许可，取 BSD），单独的 C99 目标，流式解压（`ZSTD_decompressStream`，窗口上限 `ZSTD_d_windowLogMax` 27，超了就跳过这个文件并计数）。加进来后更新 `THIRD-PARTY-LICENSES.txt` 和 CLAUDE.md 的选型表。

## Q3 增量索引

数据库单独一个：`~/.ycode/usage.db`（WAL，`PRAGMA user_version` 逐步迁移）。它是派生数据，坏了、版本不认识时整个删掉重建；也不和会话库抢写。

```sql
files(path TEXT PRIMARY KEY, src INT, dev INT, ino INT, size INT, mtime INT,
      off INT,          -- 下次从这里读（最后一个完整行之后）
      tail BLOB,        -- off 之前 64 字节，对不上说明文件被改写
      state TEXT,       -- 解析器要续上的状态（Codex：上一次的 total、当前模型、fork 边界）
      session TEXT)     -- 会话 id，ycode 的线程按它找档案
dims(id INTEGER PRIMARY KEY, kind INT, text TEXT, UNIQUE(kind, text))   -- 模型、供应商、档案、项目的字符串
hourly(hour INT, src INT, model INT, provider INT, profile INT, project INT,
       inp INT, outp INT, cr INT, cw5 INT, cw1h INT, req INT,
       cost INT,        -- 微美元，按单次请求算好再累加（Q5）
       cost_n INT,      -- 其中算出了钱的请求数；< req 时界面标“部分请求没有价格”
       PRIMARY KEY(hour, src, model, provider, profile, project))
seen(h INTEGER PRIMARY KEY, day INT)   -- 去重账本：键的 64 位哈希
quota(profile TEXT PRIMARY KEY, at INT, body TEXT)   -- Q9 的最后一次结果，冷启动先给它
```

- **游标**：每个文件记 (dev, ino, size, mtime, off, tail)。只追加的 jsonl 从 `off` 读到最后一个 `\n`，半行留到下次。ino 变了、size 变小、`tail` 对不上，就说明文件被改写或截断：把游标钉到文件末尾，**不回放旧数据**（重复计数比少算更糟），计数 `usage_rewritten`。`.zst` 写完就不再变，按 (path, size, mtime) 只解一次。agy、OpenCode 的库按表的 `idx` / `time_created` 记水位，不按字节。
- **汇总粒度**：UTC 小时。日、周、月、年都在查询时按本地时区折算（每个小时用它自己那一刻的偏移，夏令时对）。半点、三刻的时区，日界差半小时以内，可以接受；不值得把行数翻倍。
- **不存明细**：没有“每次请求一行”的表。统计页没有请求日志，按小时汇总就够了；“某一天的详情”就是那天按小时、按模型的行。一年的活跃小时 × 模型 × 来源，大约几万行。
- **去重账本**：只存键的 64 位哈希（本机约 7 万条，1 MB 左右）。保留 400 天，更早的删掉（旧消息很少再被复制进新文件，删掉的代价最多是极少几条重复）。
- **分批**：BULK 车道，一批是一个文件或 64 MB，先读到的先交；每批产出（小时 × 维度的增量 + 新的哈希 + 新的游标）交回 loop，再作为一个写任务进 DB 车道，一个事务写完（游标和汇总同进同退，中途退出不会重复也不会丢）。
- **先后**：第一次索引按文件 mtime 从新到旧，最近 30 天的先完成，界面先有数；之后打开用量页或每 10 分钟（页面开着）只 `stat` 一遍找变了的文件。不加文件监视：这些目录都很大，监视的代价比定时 stat 高。
- **读文件**：分块读（1 MB 复用缓冲），单行上限 `USAGE_LINE_MAX` 4 MB，超了跳到下一个换行（计数 `usage_line_skipped`）。只有包含 `"usage"`、`"token_count"`、`"cost"` 这些标记的行才交给 yyjson（`memmem` 预筛，本机 Claude 日志里约 1/4 的行带 usage）。
- **取消和关闭**：每批开始前看取消标志；关闭时没写库的批直接丢掉，游标没动，下次从原处接着来。
- **上限**：根目录 64 个、文件 `USAGE_FILES` 50000 个（超了按 mtime 留新的，计数）、dims 每种 10000 个（超了归到“其他”）。

## Q4 解析和去重（每种格式的规则）

- **Claude**
  - 一次回复的每个内容块各写一行，usage 重复：本机 144,203 行 usage 去重后是 69,057 次请求。键 `(message.id, requestId)`，**全局**去重（续接、复制的会话会跨文件重复，本机 141 次）；重复时留 token 合计大的那条。
  - 没有 `requestId` 的用 `(message.id, sessionId, timestamp)`。
  - `model == "<synthetic>"` 跳过（本地生成的占位，没有真用量）。
  - `subagents/` 里重放父会话的消息（同 `message.id`、不同 `requestId`）：丢掉侧链那份；侧链自己的回复照算。
  - `usage.iterations[]` 里 `type:"advisor_message"` 的按它自己的模型另算一条。
  - 缓存写拆 5 分钟和 1 小时（`cache_creation.ephemeral_5m_input_tokens` / `_1h_`），没拆的全算 5 分钟。
  - 字段是 null 的整条不要（宽松，但不猜）。
- **Codex**
  - 每个 `token_count` 用 `last_token_usage`；没有就用前后两次 `total_token_usage` 之差（被拒的记录也推进基线）；`info` 是 null 或和上一次完全相同的跳过。
  - 口径换算：`input_tokens` **含** `cached_input_tokens`，入库时新鲜输入 = input − cached，缓存读 = cached；`reasoning_output_tokens` 已经在 `output_tokens` 里，不再加。
  - 模型取最近一次 `turn_context.model`，没有就记成“未知”（不猜成 gpt-5）。
  - fork 和子 agent 的文件会重放父会话的前缀：以第一条带自己 `thread_id` 的记录为界，之前的不算。同一会话的 `.jsonl` 和 `.jsonl.zst` 同时存在时，按 `session_meta.id` 只算一份（`sessions/` 优先于 `archived_sessions/`，未压缩的优先）。
  - 顶层的 `token_usage_record` 只在它的 `response_id` 是某次压缩（`compacted.payload.compaction_response_id`）时才算，其余的和 `token_count` 重复。
- **omp**：按条目 id 去重（fork 和 `/tan` 会复制父文件）；钱直接用 `usage.cost.total`。
- **agy**：按 `request_id` 去重。protobuf 的字段号参考 ccusage 的 antigravity 适配器（只借设计）；解析器只认 varint 和长度前缀两种线型，未知字段跳过，嵌套深度和长度都有上限。仓库里还没有 protobuf 解析，写一个最小的放 `base/`（飞书设计里的 `fuzz_pbwire` 以后共用它）。agy 升级后自测里核一次：解不出 token 时这个来源标“格式不认识”，不显示 0。
- **OpenCode**：按消息 id；V2 的 fork 复制行，按 `seq` 跳过；`providerID == "claude-agent"` 的行和 Claude 日志重复，跳过。

## Q5 口径

- **四种 token**（统一后）：新鲜输入 `inp`（不含缓存）、输出 `outp`（含思考）、缓存读 `cr`、缓存写 `cw`（= `cw5` + `cw1h`）。**总量** = inp + outp + cr + cw，显示一律 `kit_count_text`（K / M / B）。
- **缓存命中率** = cr / (inp + cw + cr)，即输入侧有多少是从缓存读的。Codex 不报缓存写，它的 cw 是 0，界面在命中率旁边标“部分来源未报告缓存写”。
- **费用**（估算，界面写“按 API 价折算”）：
  - 日志自带钱的直接用（omp 的 `cost.total`、OpenCode 的 `cost`）。
  - 其余按价格表算：models.dev（`modelmeta.c` 已经在拉）补解析 `cost{input, output, cache_read, cache_write}`（每百万 token 的美元）。缺缓存价时按倍率：Anthropic 写 5 分钟 1.25×、1 小时 2×、读 0.1×；OpenAI 读 0.1×；其余读 0.1×、写 1×。
  - 长上下文分档（`cost.context_over_200k` 之类）按**单次请求**判断，所以费用在入库时逐条算好再累加，不能事后按汇总算。
  - 找不到价格的请求不算钱（`cost_n` 少一条），不当成 0 元。
  - 价格变了不回溯：已经入库的按当时的价。设置里有“按当前价格重算”（就是清空 usage.db 重建）。
- **归属**：日志里没有 base URL，所以
  - ycode 启动的会话：按 `session` 查 threads 表（agent 的会话 id → 线程 → 档案），记档案和它的供应商。
  - 其余会话：omp、OpenCode 自带 provider；Claude、Codex 按模型名经 models.dev 认供应商（`claude-*` → Anthropic，`glm-4.6` → 智谱……，规则同 `docs/agents-accounts.md` 的“认供应商和模型”，多于一个就不认），认不出就是“未知”。
  - 项目：Claude 的 `cwd`、Codex 的 `session_meta.cwd`、omp 的目录名；在 ycode 登记过的项目显示项目名，其余显示缩写的路径。

## Q6 查询和资源

- **`RK_USAGE`**：path 是查询串 `range=<day|week|month|year|all|from-to>;bucket=<hour|day|week|month>;group=<model|src|provider|profile|project>;filter=<维度=值,…>`，结果是 JSON：
  - `totals{inp, outp, cr, cw, req, cost, cost_n, hit}`，以及上一个同长度区间的 `prev{…}`（算环比）；
  - `series[]`：每个桶 × 分组前 8 名加“其他”；
  - `rank[]`：分组的排行（全部，界面虚拟化）；
  - `index{state, done, total, files}`：索引进度。
  core 按键缓存结果（`core/res.c`），汇总表有新数据时版本 +1、订阅着的重算。一次查询在 DB 车道上跑，几万行的汇总表，毫秒级。
- **`RK_USAGE_HEAT`**：path `metric=<tokens|cost|req>;year=<YYYY|last>`，结果是 366 个日值和分位阈值（5 档），热力图直接画。
- **命令**：`CMD_USAGE_REINDEX`（i1 1：清空重建）、`CMD_USAGE_SOURCES`（s1 来源，i1 开 / 关，写设置）。
- 维度和数量都有上限：`series` 最多 400 个桶（年视图按日是 366），`rank` 最多 2000 行，超了截断并带 `more`。

## Q7 额度：CLI 自己报的

**原则：额度由 CLI 自己报；CLI 不报的，只在用户另给了独立 key 时用 key 查；不读任何 CLI 的登录凭据。**

| CLI | 怎么问 | 回答里用的 | 实测 |
|---|---|---|---|
| Claude Code（订阅） | 起 `claude`（stream-json，档案的 `CLAUDE_CONFIG_DIR`），`initialize` 后发控制请求 `{"subtype":"get_usage","skip_behaviors":true}`，拿到就结束进程 | `subscription_type`；`rate_limits_available`（false 是 API key 或第三方供应商：这个档案走 Q8）；`rate_limits.limits[]{kind: session / weekly_all / weekly_scoped, percent_precise, resets_at, scope.model}`，没有 `limits` 时退到 `five_hour` / `seven_day` / `seven_day_opus` / `seven_day_sonnet` 的 `utilization`、`resets_at`；`extra_usage`、`spend`（`amount_minor` + `exponent`）；`seven_day_breakdown`（Claude Code / 网页 / 其他各占多少） | 2.1.319：0.9 s，`total_cost_usd` 0，不开对话。`skip_behaviors` 让它不去扫最近 7 天的会话 |
| Codex（ChatGPT） | 同一个 `CODEX_HOME` 有会话在跑就用那条连接发 `account/rateLimits/read`；没有就起一个短命的 `codex app-server`，`initialize` 后发它 | primary / secondary 的 `usedPercent`、`windowDurationMins`、`resetsAt`；`planType`；`credits` | 已在用（开会话时调） |
| Antigravity（agy） | `agy -p /usage --output-format json --print-timeout 30s`，在数据目录下的空文件夹里跑 | `command.data.groups[]{name, buckets[]{id, window: 5h / weekly, remaining_fraction, reset_time}}`；`reset_time` 是 1970 表示没用过（当成没有重置时间） | 1.5.26：`num_turns` 0、token 全 0 |
| omp | `omp usage --json`（档案有 `--profile` 就带上） | `reports[]{provider, limits[]{label, window{id, durationMs, resetsAt}, amount{usedFraction, used, limit, unit}, status}, resetCredits, metadata.planType}`：它登录的**每个**账号一条 | 19.4.8：4–5 s，会联网 |
| OpenCode 2 | 它本地服务的 `/api/experimental/usage/limits` | Go 套餐的窗口、预算 | 没装，13-5 再核 |

- **斜杠命令的保险**：agy 的 `/usage` 现在是本地执行的。如果哪个版本把它当成普通提示发给了模型（回答里 `num_turns > 0` 或 token 非 0），这个版本就停用这种查法、记日志，界面显示“这个版本不支持查询额度”。Claude 的 `get_usage` 同理：回答里 `session.total_cost_usd > 0` 就停用。
- **进程**：子进程走 IO 车道，30 s 截止，超时杀进程组；同一个档案同时只有一个，全局同时最多 2 个。启动环境经 `yc_agent_env`（和开会话一样）。Claude 的这次可以和现有的探测（`yc_claude_probe` 发 `initialize` / `get_settings`）合并：探测时顺带发 `get_usage`。
- **会话里的事件照常用**：Claude 的 `rate_limit_event`、Codex 的 `account/rateLimits/updated` 来了直接合并进 Q9 的结果（稀疏的只更新它带的窗口，现有的规则），这时不用再起进程去问。
- **不做**：Gemini CLI（被 agy 取代）、Cursor（CLI 有查用量的内部接口但没有命令；只能读它的 token，不做；用户在档案里另填 Cursor API key 时再说）、Grok CLI（只能读 `~/.grok/auth.json`）。GitHub Copilot 可以经 `gh api copilot_internal/user`（走 gh 自己的登录），等有 Copilot 档案再做。

## Q8 额度：API 供应商和中转

**查询的主机必须和档案 base URL 的主机相同**（同一家的另一个子域名写在预设里，算白名单），绝不把 key 发到别的主机。预设表（`providerview.c` 的 `PRESETS`）每一项加一个 `quota` 字段，指向下面的一种查法；新加的预设（sub2api、new-api、one-api、SiliconFlow）只用于额度，不带模型端点时照旧按自定义处理。

| 预设 | 接口 | 鉴权 | 换算 |
|---|---|---|---|
| GLM（bigmodel.cn / z.ai） | `GET /api/monitor/usage/quota/limit` | `Authorization: <key>` | `data.limits[]`：`unit:3, number:5` → 5h；`unit:6` → 周；`percentage` 是已用；`nextResetTime` 毫秒；`type:"TIME_LIMIT"` → MCP 次数（另一行）；`data.level` → 套餐。`success:false` 且是“没有套餐”时退到余额 `GET /api/biz/account/query-customer-account-report` 的 `data.availableBalance` |
| MiniMax（minimaxi.com / minimax.io） | `GET /v1/api/openplatform/coding_plan/remains` | Bearer | `model_remains[]` 里 `model_name == "general"`：5h 用 `current_interval_remaining_percent`（**剩余**，换成已用）、`end_time`；周用 `current_weekly_*`，status 3 表示没有周限；`base_resp.status_code != 0` 是错误 |
| Kimi Code | `GET /coding/v1/usages` | Bearer | 三种形状都认：`usage{limit, remaining, resetTime}`、`limits[].detail{…}`、`usages.{limit_5h, limit_7d, limit_month_*}{used_ratio, reset_time}` |
| Kimi（moonshot.cn / .ai） | `GET /v1/users/me/balance` | Bearer | `data.available_balance`、`voucher_balance`、`cash_balance`（负数是欠费）；.cn 人民币、.ai 美元 |
| DeepSeek | `GET /user/balance` | Bearer | `balance_infos[]{currency, total_balance, granted_balance, topped_up_balance}`，金额是字符串 |
| OpenRouter | `GET /api/v1/key`，再 `GET /api/v1/credits` | Bearer | key 的 `limit`、`limit_remaining`、`usage_daily/weekly/monthly`；credits 被拒（要管理 key）时余额是“未知”，不是 0 |
| OpenCode Go | `GET https://opencode.ai/zen/go/v1/usage` | Bearer | `usage.{rolling, weekly, monthly}{percent, resetsAt}`；403 表示没有套餐 |
| 火山方舟 Coding / Agent Plan | `POST https://open.volcengineapi.com/?Action=GetAFPUsage&Version=2024-01-01&Region=cn-beijing`，没订阅再 `GetCodingPlanUsage` | **AK / SK**（推理的 key 会被拒），火山签名 V4：HMAC-SHA256，`kDate = HMAC(SK, 日期)` 不带前缀，服务 `ark`，头 `X-Date`、`X-Content-Sha256` | 各窗口 `Quota` / `Used` / `ResetTime` 或 `Percent`；错误是 HTTP 200 里的 `ResponseMetadata.Error`。没填 AK/SK 时显示“需要火山的访问密钥” |
| 百炼 Coding Plan、百炼按量 | — | — | 没有能用 key 查的接口（只有控制台登录态、或阿里云 AccessKey 调 BSS）。显示“这个套餐不提供查询接口”和控制台链接 |
| sub2api | `GET {origin}/v1/usage` | Bearer | 三种形状：`mode:"quota_limited"` → `quota{limit, used, remaining, unit}` + `rate_limits[]{window: 5h / 1d / 7d, limit, used, remaining, reset_at}` + `expires_at`；订阅 → `planName`、`subscription{daily/weekly/monthly_usage_usd, *_limit_usd, expires_at}`；钱包 → `remaining` 即余额（USD）。`remaining == -1` 是无限。额度用完的 key 也能查 |
| new-api | `GET /api/usage/token/` | Bearer | `data{total_granted, total_used, total_available, unlimited_quota, expires_at}`，单位 500000 = $1；令牌开了 `AllowUserQuotaQuery` 才有 `user_quota`（用户钱包） |
| one-api / new-api 通用 | `GET /v1/dashboard/billing/subscription` 和 `/v1/dashboard/billing/usage` | Bearer | 默认报的是**令牌**的额度：剩余 = `hard_limit_usd − total_usage / 100`；`hard_limit_usd == 1e8` 是无限。站点设成按人民币显示时数字的含义跟着变，界面只写“额度”不写币种 |
| new-api 用户余额 | `GET /api/user/self` | 系统访问令牌 + `New-Api-User: <id>` | `data.quota`、`used_quota`；普通 key 查不到，要用户另填访问令牌和用户 id |
| SiliconFlow | `GET /v1/user/info` | Bearer | `data.totalBalance`；国内站 2026-08 起可能返回 410（据 CodexBar 的文档，未核），410 当“不支持” |
| Xiaomi MiMo、Vercel、Groq、本地 | — | — | 先不提供；可以用自定义映射 |

- **自动探测**（档案的“额度来源”是“自动”、URL 又不属于任何预设时）：依次试 sub2api `/v1/usage` → new-api `/api/usage/token/` → `/v1/dashboard/billing/subscription`，第一个形状对得上的写进档案（`quota.kind`），以后直接用。探测只发到同源，每个档案只探一次（改了 URL 或 key 再探）。
- **自定义映射**（不嵌脚本引擎，用 JSON 指针）：
  ```json
  "quota": { "kind": "custom", "path": "/api/xxx/balance", "method": "GET",
             "header": "Authorization: Bearer ${KEY}",
             "fields": { "remaining": "/data/balance", "total": "/data/total", "used": "/data/used",
                         "used_pct": "/data/percent", "resets": "/data/reset_at",
                         "unit": "CNY", "scale": 1 } }
  ```
  只能写 path（主机固定是档案的）；`${KEY}` 只能换成这个档案自己的 key；`method` 只允许 GET、POST（POST 的 body 是固定字符串）。`resets` 认 Unix 秒、毫秒和 ISO 8601。供应商对话框里有“测试”：显示取到的原始 JSON（key 打码，1 MB 内的前 4 KB）和映射出来的结果。
- **另需的凭据**：火山的 AK / SK、new-api 的访问令牌和用户 id，和 key 一样存在 `agents.json`（0600），档案里的字段名 `quota_cred`；不进命令行、数据库、日志和消息。签名在 core 里算（base 层加 SHA-256 和 HMAC-SHA256，约 200 行，单元测试用 RFC 4231 的向量）。
- **执行**：沿用 `providers.c` 的 `curl -K`（URL、头写进数据目录 0600 的临时配置文件，用完即删，启动时清残留），NET 车道，截止 20 s，可取消；响应体上限 1 MB，超了当错误。每一种查法一个解析函数（纯函数，输入响应体，输出 Q9 的形状），合成一个 fuzz target `fuzz_quota`（第一个字节选解析器）。

## Q9 额度的形状、刷新和出错

所有来源都转成同一个形状，驱动报的 `yc_ev_limits` 也并进来：

```json
{ "source": "cli|api|session", "at": 1765180000, "plan": "Max",
  "windows": [ { "id": "5h", "name": "5h|week|month|day|mcp|<原名>", "group": "Gemini Models",
                 "used_pct": 23.9, "used": 12.5, "limit": 50, "unit": "percent|USD|CNY|tokens|requests|times",
                 "resets": 1765190000 } ],
  "balance": [ { "amount": 86.2, "currency": "CNY", "kind": "cash|voucher|granted|quota" } ],
  "expires": 1767000000,
  "stale": false,
  "error": null }
```

- `error` 是 `{"kind": "auth|transient|unsupported|need_cred", "text": "…"}`，`text` 是外部程序或接口的原话（照原样传），解释用 `YC_T("core-quota-…")`。
- **资源 `RK_QUOTA`**：path 是档案 id。core 按档案存最后一次的结果（内存里在 `core/res.c` 的预算内，落盘在 usage.db 的 `quota` 表），冷启动先把落盘的给出去，标 `stale`。现在的 `RK_AGENTOPTS` 的 `limits:<agent>` 换成它：状态栏、用量页、供应商卡片读同一份。
- **刷新**：
  - 用量页开着：可见的档案，API 的最多 60 s 一次，CLI 子进程的最多 3 分钟一次。
  - 状态栏：只订阅当前会话的档案，5 分钟一次（状态栏自己订阅，不依赖用量页开着）。
  - 一轮结束后、换账号后：这个档案补一次（节流同上）。
  - 会话事件来了：直接合并，不用去问。
  - 手动：`CMD_QUOTA_REFRESH`（s1 档案，空 = 当前可见的全部），手动的节流 15 s。
  - 同一个档案同时只有一个查询，期间又要的在结束后补一次（调度层已有的规则）。
- **出错**：401 / 403 / `need_cred` → 永久，显示原因，不再重试，直到 key 或凭据改了；429、超时、5xx、网络错误 → 暂时，保留旧数据标 `stale`，退避 1 → 2 → 4 … → 30 分钟，有 `Retry-After` 就按它；形状不认识 → `unsupported`。**任何错误都不能让界面停在“加载中”。**
- **计数**（自测能断言）：每个档案的查询次数、失败次数、当前退避；子进程的启动次数和超时次数。

## Q10 界面

“用量”升成独立页面：命令面板的“打开用量”、状态栏的额度点一下都到这里；设置 › 用量留一个入口，指过来。上面一个 `kit_segmented`：**统计 | 额度**。

```
┌ 用量 ─────────────────────────── [统计 | 额度] ─────────────────────── [刷新] ┐
│ [日 周 月 年 自定义]   来源 [全部 ▾]  模型 [全部 ▾]  供应商 [全部 ▾]  项目 [▾]    │
│ ┌ 总量 ─────┐┌ 输入 ─────┐┌ 输出 ─────┐┌ 缓存命中 ──┐┌ 费用（按 API 价）┐      │
│ │ 1.5B  +12%││ 105M      ││ 22M       ││ 91.3%      ││ $412             │      │
│ │ ▁▃▅▂▇     ││           ││           ││            ││ 部分请求没有价格 │      │
│ └───────────┘└───────────┘└───────────┘└────────────┘└──────────────────┘      │
│ 趋势：按模型堆叠的柱（桶随范围：日 → 小时，周和月 → 日，年 → 周）＋命中率折线    │
│ 热力图：近一年按日，指标可切（token / 费用 / 请求数），悬停看当天                │
│ 排行：模型 | 来源 | 供应商 | 项目（分段切换；列：请求、输入、输出、缓存读、命中、  │
│       费用、占比条；可按列排序；虚拟化）                                       │
└────────────────────────────────────────────────────────────────────────────┘
┌ 额度 ──────────────────────────────────────────────────────────────────────┐
│ ◆ Claude Code · Max         5h ███████░░ 72%  2 小时 13 分后（14:30）          │
│                             周 ██░░░░░░ 31%   Opus 周 ░ 0%                     │
│ ◆ Codex · Plus              5h █░ 12%   周 ████ 66%       · 12:05 更新        │
│ ◆ Antigravity               Gemini 5h ░ 0%  周 ██ 14%   Claude 和 GPT 未使用    │
│ ◆ GLM Coding Plan · Pro     5h ██ 20%   周 █ 8%   MCP 112 / 1000 次           │
│ ◆ sub2api · team            今日 $3.2 / $20   本月 $41 / $200   12-31 到期      │
│ ◆ DeepSeek                  余额 ¥86.20                                        │
│ ◆ 百炼 Coding Plan          这个套餐不提供查询接口   [打开控制台]               │
└────────────────────────────────────────────────────────────────────────────┘
```

- **新的 kit 部件**（画在 canvas 上，颜色从主题 token 来，接口写进 `kit.h`）：
  - `kit_stat_tile`：大数字、标签、环比、迷你走势；
  - `kit_bar_chart`：堆叠柱，悬停提示，桶数随可见宽度（最多 400）；
  - `kit_line`：折线，可叠在柱上（右轴）；
  - `kit_heatmap`：53 × 7 格，5 档颜色，悬停提示；
  - `kit_meter`：额度条（替换 `usageview.c` 自画的条），超过 80% 用警告色（和 `chrome.c` 的 `LIMIT_WARN` 一致，挪进 kit 共用）。
  图表的绘制量只和桶数、格数成正比，不随数据量增长；同一个结果（资源的键和版本）的几何缓存起来。
- **按规则**：
  - 没数据时第一帧出骨架（`kit_skeleton`），数据到了淡入；换范围、换筛选时保留旧图 150 ms，柱子从旧值过渡到新值，分段切换用 `kit_segmented` 的滑块。
  - 排行表虚拟化；模型名、路径长了中间省略，悬停看全文。
  - 小窗口（1100×600、900×700）：统计卡片换成两列，热力图在自己的横向滚动区里，额度行的条变窄、窗口名换行。
  - token 一律 `kit_count_text`，时间一律 `kit_duration_text`；每行前面用厂商标志（`brandicons_table.c`）。
  - 首次索引期间顶部一行进度：“正在建立统计：1.2 / 3.9 GB，最近 30 天已完成”，已有的数先显示。
- **状态栏**：照旧显示当前会话档案的“5h 34% · 周 77%”，数据换成 `RK_QUOTA`；只有余额的档案显示余额；点它打开用量页的额度分段。
- **供应商卡片**（设置 › 账号与供应商）：每个档案的卡片上加一行额度摘要；供应商对话框加“额度来源”（自动 / 预设 / 自定义映射 / 关）、需要时的额外凭据、“测试”。
- **设置**：`PREF_USAGE_COST`（显示按 API 价折算的费用，默认开）；统计的来源开关（每个来源一个，默认全开）和“重建统计”放在用量页的“…”菜单里。

## Q11 安全和隐私

- key、AK / SK、访问令牌只出现在 0600 的 curl 配置文件里（用完即删）；签名在内存里算；日志里只写档案 id、接口的种类和 HTTP 状态。
- 只发到档案 base URL 的同一主机（预设的白名单除外）；自定义映射不能改主机。
- 不读 CLI 的登录凭据（Q7）；CLI 子进程用它自己的登录。
- 统计只读日志里的数字、模型名、id、时间和 cwd，**不读、不存对话内容**；usage.db 里没有正文。
- 外部的 SQLite 只读打开。

## Q12 远程

统计和额度都是 core 的资源。远程时就是远端机器上的日志和远端 CLI 的额度（远端 core 扫远端的 `~/.claude`），窗口这边不用另做什么。

## Q13 测试

- **单元测试**（`tests/unit/`）：每种日志格式的样例文件，覆盖重复块、跨文件重复、侧链重放、Codex 的 fork 前缀、`.jsonl` 和 `.zst` 并存、截断的最后一行、被改写的文件、超长行，断言去重后的数字；按小时汇总在夏令时切换日的折算；费用的倍率和分档；每个额度解析器的样例（含错误形状）；HMAC-SHA256 的 RFC 4231 向量；火山签名的样例。
- **fuzz**：`fuzz_usage_claude`、`fuzz_usage_codex`、`fuzz_usage_omp`、`fuzz_usage_agy`（protobuf）、`fuzz_usage_opencode`（JSON 那部分）、`fuzz_quota`（所有额度解析器和映射器）。
- **自测**：
  - USAGESTATS：假的 home（`YCODE_IMPORT_HOME` 那套），几百个日志文件、几个模型、跨一年；看日、周、月、年和热力图，悬停，小窗口截图；断言总量、命中率、排行和样例算出来的一致；再追加一段日志，断言只增量读了新的部分。
  - QUOTA：`tests/mock_api.py` 加上 Q8 的各个路径（含 429、401、形状不认识），mock 的 Claude 回答 `get_usage`，mock 的 agy、omp 输出 JSON；断言每种来源的窗口、余额、退避和 `stale`；截图额度分段。
  - 真实 CLI（手动，按 CLAUDE.md 用最便宜的配置）：`get_usage`、app-server、`agy /usage`、`omp usage` 各跑一次，核形状，核没有开对话。
- **基准**（`tests/bench.sh` 加一项）：本机全量首扫的时间和峰值内存；只追加一个文件时的增量时间；年视图查询的时间。预算：首扫期间 UI 帧时不受影响（全在 core 的车道上），增量 < 200 ms，查询 < 20 ms，core 常驻内存增加 < 8 MB。

## Q14 不做的

- 读任何 CLI 的 OAuth token 或会话 cookie 去查额度（Claude、Codex、Gemini、Cursor、Grok）。
- 改用户的 CLI 设置来拿数据（比如给交互式 Claude 装 statusLine 脚本）。
- 代理 agent 的请求来记账：档案不做协议代理（CLAUDE.md），统计只靠日志。
- 请求级的明细表和请求日志页。
- 在 app 里嵌脚本引擎跑用户的额度脚本：用 Q8 的声明式映射代替。
- 自动兑换重置额度：只显示剩几次，兑换让用户去 CLI 里做。

## 还没定的

- 首次索引是否默认开（这台机器 omp 一项就 9.7 GB）：建议默认开、最近 30 天先做、每个来源能关。
- 费用的默认显示：订阅用户看到“按 API 价折算”的钱容易误会。建议默认显示、写清楚，设置里能关。
