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

### 和设计不同的地方

- **重复里留第一条，不留大的**（Q4 写的是“留 token 合计大的那条”）：按小时累加以后再换成大的要先减后加，代价不值。本机 Claude 日志里 7 万多次请求只有 5 次重复的数字不一样。
- **Codex 的 fork 边界**：文件有 `forked_from_id`，或者出现了别的线程的 `session_meta`，就是 fork，父会话的历史（连同 `token_count` 和累计数）复制在前面。从第一条“自己的”记录开始算：带自己 `thread_id` 的 `token_usage_record`（新格式），或者 `turn_id` 是 UUID v7、时间不早于本会话 id 的 `turn_context`（旧格式：复制来的轮次 id 更早，或者是 v4）。本会话 id 不是 v7 时分不出来，照常全算。
- **fuzz 是一个 target**（设计写的是每种格式一个）：`fuzz_usage` 的第一个字节选格式，后面是文件。
- **用量页放在设置窗口里**（设计 Q10 写的是独立页面，设置里留入口）：设置窗口本身是一张大卡片、正文会滚动，放得下；命令面板直接打开它。以后要放进主窗口的标签再挪。
- **不加文件监视**：定时 stat 一遍比监视这几个大目录便宜（设计 Q3 已经这样写）。
