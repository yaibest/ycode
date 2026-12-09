# 用量统计和套餐额度：实现

设计：[`design/product/usage.md`](design/product/usage.md)（Q1–Q14）· 计划：[第 13 批](plans/13-usage.md)。这里写做成了什么样、数字和踩过的坑。

## 统计的索引（第 1 步，2026-12-08）

- **代码**：`src/core/usage/`。`uparse.c` 一行日志 → 请求（纯函数，`fuzz_usage`）；`udb.c` 是 `usage.db` 和一批的写入、价格；`uindex.c` 决定扫哪些文件、什么时候扫，扫描和批次都在 BULK 车道（串行键 `usage-db`，同一时刻只有一个任务写库）；`uquery.c` 是 `RK_USAGE`、`RK_USAGE_HEAT`（DB 车道，每次开一个只读连接）。
- **数据库** `<数据目录>/usage.db`（schema 1，WAL）：`files`（游标）、`dims`（模型、供应商、档案、项目的名字）、`hourly`（UTC 小时 × 来源 × 四个维度的和，费用是微美元）、`seen`（去重账本，键的 64 位哈希，400 天）、`quota`（额度，第 3 步用）。版本不认识或打不开就删掉重建。
- **什么时候扫**：启动 20 秒后（`YCODE_USAGE_DELAY_MS` 可改），之后每 10 分钟；`CMD_USAGE`（用量页打开时）立刻扫，i1 = 1 清空重建。正在扫时又来的请求，在这一轮结束后补一次。
- **根目录**：`~/.claude/projects`、`~/.config/claude/projects`、`$CLAUDE_CONFIG_DIR/projects`（逗号分隔的每一个）、`~/.codex/{sessions,archived_sessions}`、`$CODEX_HOME/…`、`~/.omp/agent/sessions`、`~/.pi/agent/sessions`，再加每个 Claude / Codex 档案的 `home`；按真实路径去重（账号目录链接到 CLI 自己的目录时只扫一次）。测试用 `YCODE_IMPORT_HOME` 代替家目录（这时不看环境变量）。
- **一批**：最多 64 MB（`YC_USAGE_BATCH`），文件按“主会话先、子 agent 的 `subagents/` 后，新的先”排；一个事务写完这一批的和、账本和游标，中途取消就整批回滚，游标不动。读文件 1 MB 一块，只把含 `"usage"` / `token_count` 之类的行交给 yyjson；一行超过 4 MB 跳过（`skipped_lines`）。
- **改写检测**：游标记 inode、大小、偏移和偏移前 64 字节；inode 变了、文件变短、那 64 字节对不上，都当作被改写：游标钉到文件末尾，不回放（`rewritten`）。`.jsonl.zst` 按 (大小, mtime) 只解一次；窗口超过 2^27 的不解（`refused`）。
- **价格**：models.dev 的 `cost`（`modelmeta.c` 的 `yc_meta_priced`、`yc_meta_rates_at`：按日志里的供应商、再按模型名的厂商前缀、再按任何有这个 id 的供应商找；上下文分档按单次请求）；缺缓存价时 Anthropic 写 1.25×、1 小时写 2×、读 0.1×，其他读 0.1×、写 1×；omp 自带的钱直接用。找不到价格的请求 `cost_n` 不加，界面据此标“部分请求没有价格”。

- **内存**：一批的读缓冲、行缓冲、yyjson 的解析、zstd 的窗口都从 `os/memzone.h` 的 zone 拿，128 KB 以上直接映射、释放即还（macOS 26 的 malloc 会把释放的大块一直缓存着，算进 footprint；为什么和怎么查见 `docs/testing.md` 的“用量统计的索引”）。
- **数字**：本机 12.6 GB 日志第一次全量 20–22 s，之后每轮 74–87 ms；和 ccusage 对过 Claude、Codex，逐日一致。详见 `docs/testing.md`。
- **计数**：`RK_STATS` 的 `usage` 一行（状态、文件、轮、批、记录、重复、侧链重放、跳过的长行、改写、拒绝、失败、上一轮的毫秒）。环境变量：`YCODE_USAGE_DELAY_MS`（第一轮多久后开始）、`YCODE_USAGE_RESCAN_MS`（间隔）、`YCODE_USAGE_TRACE`（每轮打一行）。

## 统计的界面（第 2 步，2026-12-09）

- **在哪**：设置 › Agent › 用量（`views/usageview.c`），页顶 `kit_segmented` 分“统计 | 额度”；命令面板“用量统计”（`picker.c` 的 `c_usage`）直接打开统计。页面每次打开（距上次画它超过 2 秒）发一次 `CMD_USAGE`，索引马上看有没有变的文件。
- **统计**：范围（日 / 周 / 月 / 年 / 全部，‹ › 往前往后翻）、来源筛选、分组（模型 / agent / 供应商 / 账号 / 项目）、“…”里的“重建统计”。五张卡片（总量带走势、输入带请求数、输出、缓存命中带缓存读、费用：价格不全时标“部分没有价格”），按分组堆叠的柱和缓存命中率折线（悬停看那一桶），近一年热力图（悬停看那一天），排行（超过 30 行进虚拟列表；窗口窄时按 费用 › 命中 › 请求 › 输入 › 输出 › 缓存读 › 占比 的优先级减列）。
- **解码一次**：`RK_USAGE`、`RK_USAGE_HEAT` 用 `ui_res_kind` 的 `decode`（`ui_usage_kinds`，`model_res_kinds` 里登记），每个版本解析一次成结构体；画的时候只读它。图表部件在 `kit/charts.c`（`kit_stat_tile`、`kit_bar_chart`、`kit_heatmap`、`kit_meter`），画进 canvas 的数据要复制（标签曾经指向调用方的栈，ASan 抓到过：画是在调用方返回之后）。
- **过渡**：换范围或分组时旧的数字保留 150 ms，新的到了淡入；柱高按桶 `cui_animate_ease`；什么都没有时出骨架。
- **自测** USAGESTATS（`tests/usage_logs.py` 造一个家目录：三种 CLI、一年、十几个模型、四十个项目，一个 Codex 文件压成 `.zst`），默认窗口和 900×700 各跑一次：卡片 5、周 7 根柱、热力图 371 天、年视图 53 根柱、按项目 40 行、页面不横向溢出；截图 `usage-stats`、`usage-stats-bottom`、`usage-stats-year`。

## 额度：API 供应商和中转（第 3 步，2026-12-09）

- **代码**：`core/usage/qparse.c`（纯函数，`fuzz_quota`）：按 base URL 的主机定查法（`yc_quota_kind_of`）、拼查询地址（`yc_quota_url`：只换路径，主机永远是 base URL 的；自定义映射的路径必须以 `/` 开头、不能有 `//`、换行和空格）、把各家的回答读成一种形状（`yc_quota_parse`）、把会话报告的窗口也读成这种形状（`yc_quota_from_limits`）。`core/usage/quota.c`：`RK_QUOTA`（键是档案 id，在 loop 上从内存立即算）、NET 车道去查、退避、存进 `usage.db` 的 `quota` 表。
- **查法**：GLM（`open.bigmodel.cn`、`api.z.ai`）、MiniMax（`api.minimaxi.com`、`api.minimax.io`）、Kimi Code（`api.kimi.com`）、Moonshot（`api.moonshot.cn/.ai`，`.ai` 美元、`.cn` 人民币）、DeepSeek、OpenRouter、OpenCode Go；百炼、Anthropic、OpenAI 的官方地址是“不支持”，火山是“需要另外的凭据”（第 5 步）；别的主机当中转：依次试 sub2api `/v1/usage` → new-api `/api/usage/token/` → 老的 billing（两个请求），第一个形状对得上的记住（存在回答的 `kind` 里，重启后也直接用）。401 / 403 在探测时立刻停。
- **档案的设置**（`agents.json`，手写；对话框里改还没做，见下）：`"quota": {"kind": "glm"}` 指定查法（mock 测试就是这样把 127.0.0.1 当成 GLM）；`"kind": "off"` 不查；`"kind": "custom"` 加 `path`、`method`（GET / POST）、`header`（`${KEY}` 换成档案的 key）、`body`、`fields`（JSON 指针：`remaining`、`total`、`used`、`used_pct`、`resets`、`plan`）、`unit`、`scale`。`quota_cred` 留给另外的凭据。设置窗口保存档案时，窗口没发来的 `quota`、`quota_cred` 保留原值（`accounts.c`）。
- **刷新**：`RK_QUOTA` 被订阅时，没有回答或回答超过 180 秒就去查（这次先给现有的）；定时器每 30 秒看一遍正被订阅（或刚放下 30 秒内）的键（`res.c` 的 `yc_res_watched`），老了就查；“刷新”按钮发 `CMD_QUOTA`（每个档案 15 秒内只算一次）。一次查询 25 秒截止。
- **出错**：401 / 403、不支持、缺凭据（包括 key 里 `${NAME}` 在环境里没有）是“持久”的：不再查，直到档案的 url、key、quota、quota_cred 变了；429、5xx、超时、没回答是“暂时”的：保留旧回答标 `stale`，等 1、2、4 … 分钟（最多 30 分钟）；形状不认识是 `shape`。界面上各有一句话，带供应商的原话。
- **Claude Code / Codex 的订阅**：`RK_QUOTA` 给的是会话报告的窗口（`yc_ev_limits` 存的，来源 `session`），会话报告时 `yc_quota_session_said` 让它重算；还没报告过的是 `waiting`。第 4 步改成直接问 CLI。
- **界面**：用量页的“额度”：每个档案一节（套餐名在标题里），窗口一行一个（百分比的画条；有用量和上限的写“$3.20 / $20.00”），余额、代金券、钱包、到期，出错的原因；还没报告的 CLI 账号合成一节。状态栏改读 `RK_QUOTA`（只有余额的档案显示余额）；设置 › 账号与供应商的卡片上每个档案多一行“额度：5h 20% · 每周 85%”（`ui_quota_summary`，按版本缓存）。
- **计数**：`RK_STATS` 的 `quota` 一行（查了几次、失败几次、记着几个档案）。
- **自测** QUOTA（`tests/mock_api.py` 加了各家的路径，按 key 决定回答：`test-key` 正常、`bad-key` 401、`busy-key` 429、`sub-key` 是 sub2api 的订阅）：六个档案（GLM、探测出 new-api 的中转、sub2api、被拒、太忙、自定义映射），断言窗口 6、余额 2、出现了 auth 和 transient 两种错误；截图 `usage-quota`、`usage-quota-bottom`。fuzz 抓到一处：GLM 的 `unit` 是个极大的数时转 `int` 溢出（UBSan），改成先截再转，输入留作种子。

## 额度：CLI 自己报（第 4 步，2026-12-09）

- **代码**：`core/usage/qcli.c`（`qcli.h`），回答的形状在 `qparse.c` 的 `yc_quota_from_cli`（`fuzz_quota` 一起 fuzz）。不读任何 CLI 的登录凭据：问的是 CLI 自己。
  - Claude Code：起 `claude --output-format=stream-json --input-format=stream-json --verbose --setting-sources=`（档案的命令、环境、`CLAUDE_CONFIG_DIR`），发 `initialize` 和控制请求 `get_usage`（`skip_behaviors`），拿到回答就结束。实测 1–2 秒，`total_cost_usd` 0，`~/.claude/projects` 里不多一个会话。
  - Codex：起 `codex app-server`，`initialize`、`initialized`、`account/rateLimits/read`。stdin 一关它就退出、不等回答（实测），所以和 Claude 一样是 loop 上的子进程（`acp.c` 的传输），每个有 30 秒的定时器。API key 登录的回答是 “chatgpt authentication required”，当作“这个账号没有套餐窗口”（持久，不再问）。
  - agy：`agy -p /usage --output-format json --print-timeout 30s`；omp：`omp usage --json`（多行的 JSON，所以不走按行的传输）。都是 pool 上的 `yc_run`（NET 车道），命令是档案的命令去掉末尾的 `acp` 再加这些参数，环境是档案的。
  - 哪个 CLI：Claude / Codex 的驱动，命令名是 `agy` / `omp` 的 ACP agent，或者 `agents.json` 的 `"quota": {"cli": "claude|codex|agy|omp"}`（mock 就这样标）。
- **保险**：Claude 的回答里 `session.total_cost_usd > 0`、agy 的回答里有 `num_turns` 或 token，就是“花了”（`spent`）：记成持久的错误，这种问法不再用（界面说明原因）。
- **并发和频率**：同时最多 2 个 CLI 子进程，没空位的记成 `queued`（界面显示“正在查”的骨架），一个结束时（0 ms 的定时器，不在回调里直接递归）接着问下一个；每个档案最多一分钟问一次（会话报告也不催它）。
- **和会话的报告**：Claude / Codex 会话里的 `rate_limit_event`、`account/rateLimits/updated` 照旧进 `RK_QUOTA`：比 CLI 的回答新就显示会话的，否则显示 CLI 的（来源 `cli` / `session`）。
- **自测不碰本机的 CLI**：`YCODE_SELFTEST` 设着时只问 `agents.json` 里标了 `quota.cli` 的（mock），内置的 Claude Code、Codex、agy、omp 一概不问；`YCODE_QUOTA_REAL=1` 手动放开（见 `docs/testing.md`）。mock 只在 `MOCK_CLI_QUOTA=1` 时回答 ycode 的这个问题（子进程带 `YCODE_QUOTA_RUN=1`），别的场景里它们像 API key 账号一样拒绝，免得 CLI 的回答和会话报告的数字抢先后、让 LIMITS 时好时坏。
- **踩过的坑**：`RK_QUOTA` 在 loop 上同步算，算的时候 `ask` 又去 invalidate 同一个键，`res.c` 会立刻再算一遍，无限递归（ASan 报栈溢出）。现在计算期间 `invalidate` 不做事（`computing`），算出来的回答本身就带着“正在查”。
- **自测** QUOTACLI：mock 的 Claude、Codex、agy、omp 各自的窗口，花了 token 的 agy 被拒；截图 `usage-quota-cli`。真实 CLI 手动跑过一次（`YCODE_QUOTA_REAL=1`，2026-12-09）：Claude Code（max，5 小时 23%、每周 14%）、Codex（plus）、Antigravity（按模型组）、omp 都答了，没有开对话。

### 还没做（挪到第 5 步）

- 供应商对话框里选“额度来源”（自动 / 指定 / 自定义映射 / 关）、填另外的凭据、“测试”按钮。现在手改 `agents.json`。

### 和设计不同的地方

- **重复里留第一条，不留大的**（Q4 写的是“留 token 合计大的那条”）：按小时累加以后再换成大的要先减后加，代价不值。本机 Claude 日志里 7 万多次请求只有 5 次重复的数字不一样。
- **Codex 的 fork 边界**：文件有 `forked_from_id`，或者出现了别的线程的 `session_meta`，就是 fork，父会话的历史（连同 `token_count` 和累计数）复制在前面。从第一条“自己的”记录开始算：带自己 `thread_id` 的 `token_usage_record`（新格式），或者 `turn_id` 是 UUID v7、时间不早于本会话 id 的 `turn_context`（旧格式：复制来的轮次 id 更早，或者是 v4）。本会话 id 不是 v7 时分不出来，照常全算。
- **fuzz 是一个 target**（设计写的是每种格式一个）：`fuzz_usage` 的第一个字节选格式，后面是文件。
- **用量页放在设置窗口里**（设计 Q10 写的是独立页面，设置里留入口）：设置窗口本身是一张大卡片、正文会滚动，放得下；命令面板直接打开它。以后要放进主窗口的标签再挪。
- **不加文件监视**：定时 stat 一遍比监视这几个大目录便宜（设计 Q3 已经这样写）。
