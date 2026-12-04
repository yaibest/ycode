# 资源层的第二版（V）

[设计总览](../README.md) · 计划：[第 10 批](../../plans/10-resource-layer.md) · 评审报告：[`research/ycode-资源层架构评审.html`](../../../research/ycode-资源层架构评审.html)

2026-12-04 · 基于 `master` `fe69ea5`

## 为什么有这一份

用户反馈：长会话、文件列表、git 信息“经常要加载好一会儿”，长会话往上翻时一屏都是骨架。评审结论（证据在报告里）：

- **骨架没错**：订阅资源、带版本、`RES_SAME`、宽限期退订、core 独立进程、按车道进线程池，这些是远程模式需要的形状，保留。
- **单步不慢**：读一页条目约 5 ms，`git status` 约 50 ms，基准里打开 1 万条的线程 34 ms。秒级的等待来自上面四层**策略**：版本的含义、缓存放在哪、车道怎么分、git 结果怎么复用；再加上打开对话要两次往返，以及没有可观测性，只能靠读代码推断。

这份文档改掉 [`research/ycode-异步资源设计.html`](../../../research/ycode-异步资源设计.html) 里的两条决定（下表），其余照旧。

| 原决定（异步资源设计） | 改成 | 条目 |
|---|---|---|
| 第 7 节：core 只存（键，版本，hash），退订后不留数据 | core 按键留最后一份结果，有字节预算；退订后监视再留一段 | V6 |
| 第 4、8 节：每个资源键独立计算，各跑各的 git | 每个 root 一份 git 快照，状态类资源从它派生 | V8 |

## 规则（加进评审对照）

1. **版本只随内容变。** 一个资源换了数据来源（内存 ↔ 数据库），版本必须变；两个来源给出的同一份数据，版本体系必须一致。
2. **客户端发现对不上时，重试有界。** 同一版本只重试一次，还对不上就把上游（索引、快照）从头再取；不允许每帧重发。
3. **车道表达隔离，而不是工具。** 用户正在看的读取不能排在后台维护（checkpoint、统计、lint）后面；后台任务不能占满一条车道的全部位置。
4. **同一事实只算一次。** 一个 root 的工作区状态由一次 git 调用得到，派生出的资源不各自再起 git。
5. **先给旧的，后台再算。** 有旧结果就先显示旧结果并标“刷新中”；只有从来没有过结果时才出骨架。
6. **性能结论要有数字。** 每一步用 V3 的追踪和争用基准验收。

## 条目

级别、量、依据的含义同 [README](../README.md)“怎么读条目”。

### V1 版本随内容 · P0 · 小（已做最小修复）/ 中 · 实测

**现在**：`RK_ITEMS` 的版本是 `t->items_ver`（内存里的计数器），条目自己的 `ver` 不存进数据库。core 释放空闲线程（`state.c` 的 `yc_flush_all`，`YC_UNLOAD_SECONDS`）后，索引和页改由数据库提供，条目版本都是 0；`items_ver` 原来不变，UI 回来时被告知 `RES_SAME`，继续用内存版本大于 0 的旧索引；它没有副本的页从数据库取来，`page_fill` 判定过期、刷新、又是同一份，无限循环，条目一直是骨架，同时占着 DB 车道。

**已做（12-04）**：释放时 `t->items_ver++`，UI 回来拿到一份和数据库一致的新索引。自测 `LONG` 加了一步（见 V2）。

**彻底的做法**：`items` 表加 `ver` 列（`PRAGMA user_version` 迁移一步），`yc_item_save` 写它，`page_row` / `index_row` 读它，`install` 读回来。这样内存和数据库给出的东西完全一样，释放内存不再需要改版本。`items_ver` 也存进 `threads` 行，core 重启后版本继续往上走（现在重启后从 0 开始，靠 epoch 兜住）。

**验收**：自测 `LONG` 的“索引错位”一步仍过；新加一步：线程被释放（测试里把 `YC_UNLOAD_SECONDS` 用环境变量调到 1 s）后回来，不再重新取整份索引（`RES_SAME`），页正常填入。

### V2 对不上时重试有界 · P0 · 小 · 已做

**做法（12-04 已做）**：`model.c` 的 `use_page` 对同一页、同一版本只刷新一次；回来还是对不上，就用新加的 `ui_res_resync`（忘掉手里的版本，从头再取）重新取索引。`ui_res_refetch` 不能用于此：同版本的快照会被 `ui_res_apply` 当成已有的丢掉。

**验收**：自测 `LONG` 的 `resync` 一步：第一页的条目版本人为调高、丢掉页的副本、滚到顶部；去掉修复时 8 条全是骨架、5 s 后仍是，修复后 8/8 有正文（`resyncs=1`）。

**还要做**：找一遍别的“对不上就 `ui_res_refresh`”的地方，按同一规则改。

### V3 可观测：追踪、车道统计、争用基准 · P1 · 小 · 已做（12-04）

**现在**：异步资源设计第 14 节计划的 `YCODE_TRACE_RES`、车道等待和运行时间的 p95、`contention` 基准都没做。`yc_sched_get_stats` 只有 `longest_wait`，没有地方读。这次评审的排队部分只能推断。

**做法**：

- `sched.c` 记每个任务的排队时间和运行时间，按车道做直方图（固定 16 个桶，不分配）；`YCODE_TRACE_RES=1` 时，排队超过 100 ms 或运行超过 500 ms 的任务把键、车道、优先级、两个时间打到 stderr（和 `core.log`）。
- 资源层记“订阅到第一份数据”的时间（core 侧：`yc_res_sub` 到 `publish`；UI 侧：`CMD_SUB` 发出到 `RS_READY`），也进直方图。
- 一个调试用的资源 `RK_STATS`（core 的车道统计、缓存字节、键数），设置窗口的“关于”或命令面板里能看；自测能断言。
- `tests/bench.sh contention`：后台不停跑 checkpoint、全文搜索、`git status`（`YCODE_FAKE_GIT_SLOW` 加慢），同时打开 Git 视图、展开文件夹、打开长线程并滚到中间，记录各自第一份数据的 p50、p95。先只记录，V4–V9 做完后定预算。

**验收**：`contention` 有数字，写进 `docs/testing.md`；追踪在一次真实使用里能指出哪个任务占着车道。

**已做（12-04）**：`base/hist.c`、调度器和资源层的直方图、`RK_STATS`、`YCODE_TRACE_RES`（每个计数最多 2000 行）、`bench.sh contention`；实现说明在 `docs/core.md`“量车道和订阅”，数字在 `docs/testing.md`“争用”。还没有界面（设置或命令面板里看 `RK_STATS`），等需要时再加。

**数字改了什么**（详见 testing.md）：

- 排队几乎全在 GIT 车道：checkpoint 和 turn 统计在 5 万文件的仓库上每个 1.5–1.9 s，彼此排队 2–3.3 s，发一条消息要等 4–5 s 才开始，读取在后面等到 850 ms。**V4 排第一。**
- `RK_CHANGES` 每次重算 660 ms，agent 在写时每秒一次：V8 里“只对变了的文件算 +/-”提前，可以和 V4 一起做（给它自己的 `min_ms`，比如 3 s，看不见时不算）。
- 根文件夹安静时就要 200 ms（一次 `check-ignore` 带 501 个名字）：V5 提前到和 V4 一起。
- 对话页在争用下也只要 10 ms：长会话的骨架就是 V1 的缺陷；V9、V10 不急。

### V4 车道按隔离分 · P1 · 中 · 已做（12-04）

**现在**：GIT 车道 2 个位置（`sched.c` 的 `CAP`）。上面跑的有：界面正在看的读取；监视触发的重算（每个 `WATCH_ROOT` 键每秒最多一次，每个 worktree 一套）；每个 turn 前后两次 checkpoint（`git add -A` 扫整个工作树）；turn 结束的统计加 lint（`jobs.c` 的 `yc_job_turn_end`，lint 是 CPU 活，最长 `LINT_SECONDS` 20 s）。优先级只决定排队顺序，不留位置，几个 agent 同时在跑时两个位置几乎一直被占。

**做法**：

- 车道表改成：`GIT`（只读的 git，资源用）、`GITW`（改仓库的和维护：checkpoint、turn 统计、提交、暂存、stash、worktree 创建删除；都是 KEEP，按仓库串行）。两条各 2 个位置，`POOL_THREADS` 相应加大，保证各车道上限之和小于线程数。
- turn 结束的 lint 拆出来，放到 BULK；统计（diff）留在 `GITW`。
- 每条车道里后台优先级（`YC_PRIO_BACKGROUND`，包括监视触发的“安静”重算）最多占 `CAP - 1` 个位置，留一个给可见的首次订阅。
- 读 git 主要在等子进程，`GIT` 的上限按 V3 的数字再调。

**验收**：`contention` 里“打开 Git 视图到出数据”的 p95 降下来（目标在 V3 定）；`test_sched` 加“后台任务占不满车道”。

**已做（12-04）**：`YC_LANE_GITW`（2 个位置，池 14 个线程），`yc_sched` 把请求 GIT 的 KEEP 任务放到 GITW（不用逐处改）；车道最后一个位置只给可见优先级；资源层把监视触发的重算降成 `YC_PRIO_PREFETCH`；turn 统计只留下文件的前后文本，lint 交给 BULK 上的另一个任务（`jobs.c` 的 `lint_work`），查完才设待验收；`RK_CHANGES` 的 `min_ms` 3 s。`test_sched` 加了 GITW 和“后台占不满”两项。`contention` 前后（p95）：GIT 车道最长排队 3.3–13 s → 0.67 s；有负载时 git 状态 261 → 120 ms，文件索引 136–320 → 111 ms，分支 108–313 → 93 ms。没变的：工作区改动 p50 约 714 ms（是它自己的计算，不是排队，见 V8），根文件夹约 200 ms（重新取的那一次仍要 `check-ignore`，见 V5）。

### V5 文件夹列表节流 · P1 · 小 · 节流已做（12-04）

**现在**：`RK_DIR`（`files.c` 的 `yc_res_dir`）每列一次都跑一次 `git check-ignore`（`mark_ignored`，分批），走 IO 车道；`WATCH_DIR` 的 `min_ms` 是 0，agent 连续写文件时展开的文件夹反复重新列出，每次都起 git。

**做法**：`RK_DIR` 的 `min_ms` 设成 500；V8 做了之后忽略标记从 git 快照取，不再起 `check-ignore`（不在仓库里的文件夹照旧没有标记）。

**验收**：自测 `WATCH`（别人改了文件）照过；`contention` 里“展开文件夹”的 p95。

### V6 core 留结果，先给旧的后台再算 · P1 · 中 · 已核

**现在**：core 只记（键，版本，hash）。退订后撤掉监视、标脏，重新订阅时一定重算；UI 的副本是唯一的缓存，受 2 s 宽限、300 s、32 MB、512 个键四个限制。副本没了就只能出骨架，并且要排上面那几条车道。远程时每次还多一个网络往返。

**做法**：

- `core/res.c` 的 `entry` 加 `blob`、`n`：每个键留最后一次发布的结果。总量有字节预算（`YC_RES_KEEP_BYTES`，先定 64 MB），超了按 `last_used` 淘汰没人订阅的；在线程池上算完的 blob 本来就要交给发送，发送改成发一份拷贝（或者引用计数的 blob，看编码层哪个省）。
- 退订后监视再保留 `YC_RES_LINGER`（30 s，和线程释放内存一致）。期间有变化只标脏，不算。
- 重新订阅：没脏且客户端版本相同 → `RES_SAME`；没脏、客户端没有 → 直接发留着的（不用算）；脏了 → 先发留着的，`seq = 2` 表示“旧的，正在重算”（UI 置 `refreshing`），同时排一次计算。
- 不留的：流式的（`RK_SEARCH`）、单次用的（`RK_BACKUP`）、大的（单个超过 4 MB 的只留版本和 hash）。

**和“一份数据只存一份”的关系**：core 和 UI 是两个进程，留一份结果是跨进程的缓存，有预算、有计数；远程时客户端本来就要它。写进 CLAUDE.md 的规则说明。

**验收**：`contention` 里“离开 5 分钟后回到 Git 视图、文件树”不出骨架；`test_res` 加：退订、留着、变化标脏、重订先给旧的再给新的；缓存字节在 `RK_STATS` 里看得到。

### V7 UI 缓存按种类分预算 · P2 · 小 · 已核

**现在**：`ui/res.c` 退订后的副本共用 32 MB、300 s，键最多 512（`UI_RES_MAX`）；每个文件的 blame、改动标记、每页对话、每个文件夹各占一个键，小键会把大而有用的（对话页、Git 列表）挤掉。

**做法**：`ui_res_kind` 加一个“组”（对话、文件、git、其他），每组自己的字节预算和最长保留；键上限提到 2048（`RES_SLOTS` 同步到 4096）。V6 做完后 UI 缓存可以小一些，因为 core 那边有一份。

**验收**：`test_res` 加按组淘汰；`bench.sh memory` 不退步。

### V8 每个 root 一份 git 快照 · P1 · 大 · 已核（做法要先量）

**现在**：一次文件变化，同一个 root 的 `RK_GITSTATUS`、`RK_CHANGES`（第 0 轮）、`RK_AGENTCHG`、`RK_FILEINDEX`、`RK_LOG`、`RK_STASHES` 各起一次 git，每个 worktree 再来一套；`RK_DIR` 另外每列一次 `check-ignore`。

**做法**：

- 一个 core 内部的资源 `RK_GITSNAP`（不发给 UI）：一次 `git status --porcelain=v2 -z --branch --untracked-files=all --ignored=matching`，得到 HEAD、分支、每个路径的状态、未跟踪、被忽略的（整个被忽略的文件夹只列文件夹本身）。
- `res.c` 的 provider 加 `depends`：派生资源在 loop 上或池上从快照的 blob 算，快照版本变了它们才失效。`RK_GITSTATUS`、`RK_DIR` 的忽略标记、`RK_CHANGES`（第 0 轮）的文件列表、`RK_FILEINDEX` 的未跟踪部分从快照派生；`RK_CHANGES` 的 +/- 仍要读文件内容算，只对快照里变了的文件做。
- `RK_LOG`、`RK_STASHES`、`RK_BRANCHES` 只在 HEAD 或 refs 变了时重算（快照里的 HEAD 和 `.git` 的监视），不再对工作区的每次变化重算。
- 先在 5 万文件的基准仓库（`bench.sh` 已有）和一个有大 `node_modules` 的仓库上量 `--ignored=matching` 的开销，开销大就把忽略标记留给 `RK_DIR` 按需取（照现在的做法）。

**验收**：一次文件变化，一个 root 只起一次 `git status`（追踪里数）；`contention` 的 git 类 p95；现有 git 自测全过。

### V9 打开对话一次往返 · P1 · 小 · 已核

**现在**：订阅 `RK_ITEMS` → 等索引 → 下一帧算出可见范围 → 订阅 `RK_PAGE` → 再等。两次往返，而且都在帧末才发；本机几十 ms，远程是几百 ms。

**做法**：线程的条目数在 `EV_SUMMARY` 里（`item_count`），尾页的页号由它算出。打开线程时和 `RK_ITEMS` 同一帧订阅尾页（`chat.c` 里“nothing”那一支已经在取尾页，只是要等 `nitems`）；条目数在这期间变了由 `page_fill` 的 seq 检查兜住。

**验收**：自测 `OPENFRAMES` / `SWITCHFRAMES` 的帧序列里骨架帧数变少；`research/bench/thread/run.sh` 打开时间。

### V10 按滚动方向预取 · P2 · 小 · 已核

**现在**：`model_items_window` 取视图上下各一屏外加一屏的页，都是可见优先级；快速滚动时页跟不上。

**做法**：记住上一帧的滚动方向，往那个方向再多取两页，优先级 `YC_PRIO_PREFETCH`；离开的页照旧释放正文（副本在缓存里）。

**验收**：自测 `LONG` 加“快速往上滚 20 屏”，每一帧骨架的条目数；内存不涨。

### V11 登录 shell 的环境存盘 · P2 · 小 · 实测

**现在**：要启动程序的资源（`needs_env`，所有 git 类）等 core 捕获登录 shell 的环境；本机 `zsh -i -l` 热的 0.8 s、冷的 4.8 s。每次 core 启动（开发时每次重新构建）都要等。

**做法**：捕获到的环境存进数据目录（`env.cache`，0600，只存变量名和值，不进日志）；启动时有缓存就先用它，`yc_env_ready` 立即为真，后台照常重新捕获，结果不同就替换并让 `needs_env` 的资源重算。缓存超过 7 天或 shell 路径变了就不用。

**验收**：自测“挂住的登录 shell”照过；第二次启动时 git 资源不等环境（追踪里看订阅到数据的时间）。

### V13 一个 turn 的 checkpoint 不拍两次 · P1 · 中 · 实测（12-04）

**现在**：turn N 结束时 `yc_job_turn_end` 拍 ref N（“之后”），下一条消息发出前 `yc_job_checkpoint(t, t->turn - 1)` 又拍 ref N（“之前”），两次在同一个仓库上串行。追踪（`contention`，5 万文件）：一轮刚结束就发下一条消息时，消息的 checkpoint 先排在 turn 统计后面 2–3 s，自己再跑约 1.6 s，agent 要 4–5 s 后才开始；而两份快照的内容通常一样（中间没人改文件）。另外两次 `contention` 里各有一个 turn 统计跑了 25–27 s，另两次没有，原因没查清（猜是新仓库第一次建 checkpoint 的长期 index，未核实）。

**做法**：消息的 checkpoint 发现同一线程的 turn 统计还在排队或在跑时，等它拍完，再看它之后这个工作区有没有变化（监视事件，或者便宜的 `git status` 比较），没变就直接用 ref N，不再拍；变了才重拍。turn 统计本身拆开：先拍 checkpoint（挡着消息的只有这一部分），再把计数排成另一个任务。

**验收**：`contention` 记“发消息到 agent 开始”的时间（现在约 4–5 s），目标在拍一次 checkpoint 的时间以内；checkpoint 的内容不变（同一工作区下 tree 的 oid 相同）。

### V12 core 键表的查找 · P3 · 小 · 已核

**现在**：`core/res.c` 每次订阅、失效、监视事件都线性扫最多 4096 个键（`find`、`yc_res_paths_changed` 是键数乘路径数）。现在不是瓶颈。

**做法**：动到 V6 时顺手改成 hash 加按 root 的链表，和 `ui/res.c` 的 U6 一样。

## 不做的

- 不回到“core 推全部数据”；不在 UI 加通用查询缓存。
- 不做抢占：正在跑的任务不会因为来了更急的而被停下（取消只用于没人要的）。
- 页仍按位置（第 n 个 64 条）分；回退截断会让之后的页全部失效，可以接受。
