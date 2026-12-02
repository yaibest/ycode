# core 的数据通路（K）

[设计总览](../README.md) · 计划：[第 3 批](../../plans/03-large-repo-performance.md)

K10、K11（内存、体积、启动的预算）在 [`benchmarks-budgets.md`](benchmarks-budgets.md)。

## 两条最要紧的

### K1 流式文本按 loop 轮次合并 · P1 · 中 · 已核

**现在**：每个片段发一条 `EV_APPEND`（`state.c:416`）。走套接字时每个片段是 5 次分配、两次复制、一次 write。CLAUDE.md 的规则是“流式文本每轮 loop 合并成一条消息”，代码没做到；规则留着，改代码。

**做法**：

- 每个线程一个“待发的追加”缓冲。`yc_ev_text` 只往条目和这个缓冲里追加。
- 用 `uv_check`（每轮 loop 末尾）把每个线程的缓冲发成一条 `EV_APPEND`。
- 同一条目之外的事件（新条目、截断）到来前先冲掉缓冲，保持顺序。
- 编码直接写进连接的帧缓冲，省掉中间那次 malloc。

**验收**：基准 `stream`（每秒 500 个片段，走套接字）前后对比 core 的 CPU 和 UI 每帧应用的事件数；现有的流式自测不变。

### K2 checkpoint 用带 stat 缓存的长期 index · P1 · 中 · 审计

**现在**：每次 `read-tree` 进全新的临时 index 再 `add -A`（`gitops.c:377`）。没有 stat 缓存，git 重新哈希每个跟踪文件；每轮两次，第一次还挡着消息发给 agent。大仓库上这是“发出消息到 agent 开始”的主要延迟。

**做法**：每个 root 留一份长期的 checkpoint index（数据目录里，按 root 路径的 hash 命名）。第一次从 `.git/index` 复制，之后每次直接 `add -A`，stat 缓存一直有效。index 损坏或版本不对就删掉重建。仍然不动用户的暂存区。

**验收**：基准 `checkpoint`（5 万个文件）量出前后；checkpoint 的内容和旧做法一致（同一工作区下 tree 的 oid 相同）。

## 其余

| 编号 | 问题 | 做法 | 级 | 量 | 依据 |
|---|---|---|---|---|---|
| K3（已做 11-30：按条目版本缓存，追加时增量数行） | 线程索引快照每次订阅对每个条目重新数行、`strlen`（`state.c:304`、`:1076`），O(总字节) | 行数、文字长度、输出长度作为条目的字段，追加时增量更新 | P1 | 小 | 审计 |
| K4 | 多余的整块复制：保存文件再复制一遍文档（`files.c:409`，最多 64 MB）；`RK_IMAGE` 多一次 memcpy（`files.c:501`）；UI 的对话页正文在资源 blob 和条目里各一份（`ui/model.c:657`） | 保存：像 `CMD_ATTACH_IMAGE` 那样把消息的 blob 交出所有权。图片：解码直接写进要发的 blob（和 B8 同一改动）。对话页：条目的文字指向页 blob 里的切片，页释放时一起失效 | P2 | 中 | 审计 |
| K5 | 每秒落盘把每个脏条目整行重写：流式中的条目每秒写一遍全文（`state.c:378`）；`SQLITE_TRANSIENT` 再复制一遍（`store.c:29`） | 流式中的条目只在停顿 2 秒、长度翻倍、或结束时写（异常退出最多丢最近 2 秒，agent 自己的会话文件里还有）。落盘期间文字不变，改用 `SQLITE_STATIC` | P2 | 小 | 已做 12-02：流式中的条目（线程在跑、是开着的文字或思考）停 2 秒、长度翻倍或这一轮结束才写（`state.c` 的 `stream_waits`），关闭时全写；条目的正文用 `SQLITE_STATIC` 绑定（`bind_text_kept`，只在写条目那两条语句里） |
| K6 | agent 选项每次变化都重解析、重写所有 agent 的（`agents.c:545`，最多 32 × 64 KB） | 每个 agent 一行，只写变了的；写入去抖 1 秒 | P2 | 小 | 已做 12-02：改了只标脏，跟着每秒的落盘（和关闭时）写一次；直接把存着的 JSON 拼起来（进来时校验过一次），不再逐个重解析。没改成每个 agent 一行 |
| K7 | 语句缓存只有 8 个位置，常用的有 12 条（`store.c:42`） | `CACHED_MAX` 改成 32；调试构建里缓存满了就 assert | P2 | 小 | 已做 12-02：`CACHED_MAX` 32（23 处在用），满了调试构建 assert |
| K8 | 终端环形缓冲逐字节带取模复制（`termhost.c:63`）；ACP 传输每次读 malloc 64 KB（`acp.c:69`） | 环形缓冲按两段 memcpy；读缓冲每个连接复用一块 | P3 | 小 | 已做 12-02：环形缓冲进出各最多两次 memcpy（`ring_in` / `ring_out`，扩容时按两边都不绕回的段复制）；ACP 每个连接一块 64 KB 的读缓冲（`rbuf`，两条管道共用，用完即还） |
| K9 | MCP 的 `read_thread` 和交接文本从第 0 条构建整份再只留末尾（`mcp.c:227`、`handoff.c:27`） | 从末尾往前取到字节预算为止。交接文本第二版（[`agent/handoff.md`](../agent/handoff.md) 的 G22）会重写这一段，一起做 | P3 | 小 | 审计 |

资源发布时在 loop 上哈希整个 blob 是 C6，在 [`stability/loop-deadlines.md`](../stability/loop-deadlines.md)。
