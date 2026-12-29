# 第 10 批：资源层的第二版

[计划总览](README.md) · 设计：[资源层的第二版](../design/performance/resource-layer.md)（V1–V12） · 评审报告：[`research/ycode-资源层架构评审.html`](../../research/ycode-资源层架构评审.html)

**状态**：第 0–2、2b、6 步做完，第 4、5 步做了一部分（2026-12-04，见下表）；第 3 步和第 4、5 步的其余没做。

**已定（用户，12-04）**：

- 资源层的骨架保留；改版本、缓存、车道、git 复用四层策略。
- core 按键留最后一份结果，先给旧的后台再算（V6，改掉异步资源设计第 7 节“core 只存 hash”）。
- 每个 root 一份 git 快照，状态类资源从它派生（V8，改掉“每个键独立计算”）。

## 目标

长会话、文件列表、git 信息在真实使用（几个 agent 同时在跑、离开一会儿再回来）时不再长时间停在骨架上，并且**有争用下的数字证明**。

## 范围和顺序

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 设计 |
|---|---|---|
| 0（已做 12-04） | 线程释放内存时版本加 1；页对不上时重试有界、改取索引（`ui_res_resync`）；自测 `LONG` 的 `resync` 一步 | V1（最小）、V2 |
| 1（已做 12-04） | 追踪、车道直方图、`RK_STATS`、`bench.sh contention`（只记录；数字在 `docs/testing.md`“争用”） | V3 |
| — | **看过数字（12-04）**：排队几乎全在 GIT 车道（checkpoint、turn 统计、`RK_CHANGES` 的 660 ms 重算）；对话页不受争用影响。第 2 步加上 `RK_CHANGES` 的节流；第 3 步不急，可以排到第 4 步之后 | |
| 2（已做 12-04） | git 拆成 `GIT`（读）和 `GITW`（写、维护）；lint 移到 BULK；后台最多占 `CAP - 1`；`RK_DIR` 节流；`RK_CHANGES` 自己的 `min_ms` | V4、V5、V8 的一部分 |
| 2b | K2 的长期 index 不再每轮重建（`read-tree --reset`，12-04 已做：一次 checkpoint 1.6 s → 约 0.15 s）；“不拍两次”看数字再定 | V13 |
| 3 | 打开对话一次往返；按滚动方向预取；条目版本存进数据库 | V9、V10、V1（彻底） |
| 4（V6 已做 12-04） | core 留结果、监视多留 30 s、先给旧的后台再算（已做）；UI 缓存按种类分预算、core 键表 hash（没做） | V6、V7、V12 |
| 5（先做了量出来的那部分，12-04） | 文件文本一次批量读（工作区改动 1522 → 121 ms p95）、忽略标记一次 `ls-files`（根文件夹 256 → 88 ms）；“每个 root 一份快照”的剩余收益小，等数字再定 | V8、V5 |
| 6（已做 12-04） | 登录 shell 的环境存盘：第二次启动不等 shell（agent 列表 3.3 s → 0 ms） | V11 |

## 完成标准

- `bench.sh contention` 各项定了预算，不 OVER；数字写进 `docs/testing.md`。
- 现有基准不退步：`bench.sh` 默认项、`research/bench/history/run.sh`、`research/bench/thread/run.sh`。
- 一次文件变化，一个 root 只起一次 `git status`（追踪里数）。
- 每一步的实现说明写进 `docs/core.md` / `docs/ui.md`；V6 改到的规则同步 CLAUDE.md（“core 只存 hash”的说法、跨进程缓存的预算）。
- 全量 `tests/run.sh`、`tools/fuzz.sh replay` 过。

## 不做

- 不做抢占和通用查询缓存（见设计“不做的”）。
- 远程相关的部分（客户端磁盘缓存、按客户端的预算）留给第 9 批。
