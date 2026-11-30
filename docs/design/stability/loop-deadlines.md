# core 的 loop、截止时间、退出（C）

[设计总览](../README.md) · 计划：[第 1 批](../../plans/01-correctness.md)、[第 2 批](../../plans/02-reclaim-deadlines.md)

## 目标状态

- **loop 上没有任何 `yc_run`。** C1 做完后删掉 `LOOP_RUN_SECONDS`；调试构建里在 loop 线程调 `yc_run` 就 assert。
- **loop 上没有会睡眠或无限重试的写。** 写不完的留在队列里，等可写事件。
- **退出有 2 秒上限**，任何任务都拖不过它。
- **一条车道卡住不挡别的车道**，网络 git 任务可以手动取消。

## 条目

| 编号 | 问题 | 做法 | 级 | 量 | 依据 |
|---|---|---|---|---|---|
| C1（已做 11-30） | 新建工作树在 loop 上同步跑 `git worktree add`，最长 10 秒（`core.c:393`）；MCP 的 `start_thread` 默认走这条路，一次 agent 调用就能让所有会话和终端停住，大仓库还会被杀在半路 | GIT 车道的任务，会话先以“准备中”出现。就是工作树的第 1 步，见 [`worktree/model-create.md`](../worktree/model-create.md)，不单独做一个过渡版本 | P0 | 中 | 已核 |
| C2（已做 11-30） | 往终端写：EAGAIN 时睡 2 ms 重试、没有次数上限（`pty_posix.c:154`）；Windows 在 loop 上同步 `WriteFile`（`pty_win.c:219`） | 每个终端一个输入队列，上限 1 MB，超了丢掉这次粘贴并提示。POSIX：写不完的留在队列里，`uv_poll` 等可写再写。Windows：输入单独一个线程 | P0 | 中 | 已核 |
| C3（已做 11-30） | 附件图片在 loop 上读入并 base64（`state.c:893`，经 `driver->prompt`）：每张最多 10 MB、每条消息最多 16 张 | 发消息前本来就有 checkpoint 任务：把“读附件、编码”放进同一个任务（或它前面的 IO 任务），`prompt` 只拿编好的数据 | P1 | 中 | 审计 |
| C4（已做 11-30） | 退出没有 2 秒上限：`yc_sched_shutdown`（`sched.c:202`）不动 KEEP 任务，`cmd_quit` 不设定时器，push / pull / fetch / checkpoint 最长拖 120 秒 | `cmd_quit` 起 2 秒定时器，到时把还在跑的 KEEP 任务也取消（杀进程组）。保存文件这类毫秒级的不受影响。自测：睡 30 秒的假 push，断言退出在 3 秒内 | P1 | 小 | 已核 |
| C5（已做 11-30） | 网络 git 任务不能取消；NET 车道只有 1 个位置，卡住的 push 挡住写提交信息、建 PR、登录状态、模型列表 | push / pull / fetch 带键（root），进行中时提交卡片显示进度和“取消”（`CMD_GIT_CANCEL` → `yc_sched_cancel_key`）。NET 放宽到 3，同一个 root 的网络 git 任务仍串行（串行键已有） | P1 | 中 | 审计 |
| C6（已做 11-30） | 资源发布时在 loop 上逐字节哈希整个 blob（`core/res.c:191`）：图片最多 16.7 MB、文件索引最多 16 MB | 哈希在工作函数末尾算好，随结果带回 | P1 | 小 | 已核 |
| C7 | 大的 SQLite 写在 loop 上：删除会话、项目、回退时级联删条目（`core.c:701`、`:89`、`:626`）；导入一次标脏 2000 条 | 删除分块：先把会话标记为已删（一条 UPDATE，立即从列表消失），条目每轮 loop 删 500 行；启动时接着删上次没删完的。导入的写入同样分块 | P2 | 中 | 审计 |
| C8 | 非子进程的线程池任务没有截止时间；IO 车道（2 个位置）同时管项目文件和对话页，挂掉的网络盘会拖住对话 | 对话页和线程索引（只读数据库）换到单独的车道 DB（2 个位置）。文件读取本身没法中断，但不再挡对话 | P2 | 小 | 审计 |

## 车道（改完后）

| 车道 | 位置 | 管什么 | 变化 |
|---|---|---|---|
| IO | 2 | 项目文件 | 对话页移出 |
| DB | 2 | 对话页、线程索引 | 新（C8） |
| GIT | 现状 | 本地 git，含工作树的创建和删除 | 接收 C1 |
| BULK | 现状 | 搜索、检查工具、大小统计 | 接收 lint 的工具检查 |
| NET | 3 | 网络 git、模型列表、登录状态 | 1 → 3（C5） |
| POLL | 每个渠道 1 个 | bot 的长轮询 | 新，见 [`bot/channels-security.md`](../bot/channels-security.md) |

## 和 agent 侧的超时的关系

对 agent 的请求超时（握手 30 秒等）是另一组：[`agent/driver-turn.md`](../agent/driver-turn.md) 的 G5、G12。两组一起做完后，core 里“可能永远不回来”的等待应当只剩“模型在想”这一种，而它在标题栏有“N 分钟没有动静”的显示。
