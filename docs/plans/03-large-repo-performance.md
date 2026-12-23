# 第 3 批：大仓库的性能

[计划总览](README.md) · 前置：[第 2 批](02-reclaim-deadlines.md)

## 目标

每帧耗时、内存、“发出消息到 agent 开始”的时间不随仓库文件数和文档大小增长，并且**有基准数字证明**。

## 范围

| 条目 | 内容 | 设计 |
|---|---|---|
| T3、T4 | 自测 4 路并行；本机 `make check` 和 pre-push 钩子 | [testing](../design/stability/testing.md) |
| T6、K11 | 补十项基准；启动预算拆成两条 | [benchmarks-budgets](../design/performance/benchmarks-budgets.md) |
| U3、U4、U5、U6 | 四个小改动（不等基准） | [ui-frame](../design/performance/ui-frame.md) |
| U1、U2 | 文件树虚拟化；只为展开的目录订阅 | 同上 |
| K1、K2、K3 | 流式文本合并；checkpoint 的长期 index；线程索引快照 | [core-datapath](../design/performance/core-datapath.md) |
| U7–U11、S3 | Git 列表、会话列表、快速打开、Markdown 预览、diff 着色；按 id 的表 | [ui-frame](../design/performance/ui-frame.md) |
| U13、U14、U15、S4 | 会话存档脏标记；到达时解码；代码块缓存键；草稿按需分配 | 同上 |
| K10 | 内存多出的 19 MB 的来源（体积预算已定为 8 MB，不再是这一批的事） | [benchmarks-budgets](../design/performance/benchmarks-budgets.md)、[testing](../design/stability/testing.md) |
| C8 | 对话页换到 DB 车道 | [loop-deadlines](../design/stability/loop-deadlines.md) |

有空就做：T5（Release 编译掉自测和测试钩子）、K4–K9、U16、U17、S2（随 U4、U9）、B11（随 U7）。（12-02：K5–K8、U16、U17、B11 已做，S2 12-01 已做；剩 K4、K9；T5 12-23 在第 20 批做了）

## 顺序

1. **T3、T4**：之后每一步验证更快。
2. **T6、K11**：只记录，不定预算。
3. U3、U4、U5、U6（一天的量）。
4. **看数字，重排第 5–7 步。** 下面是没有数字时的默认顺序。
5. U1、U2。
6. K1、K2、K3。
7. U7、U8 + S3、U9、U10、U11 → U13、U14、U15、S4。
8. K10 的内存二分穿插着做。

## 完成标准

- 十项新基准都在 `tests/bench.sh` 里，数字记进 `docs/testing.md`；看过数字后定了预算的项不 OVER。
- 现有基准不退步（`bench.sh` 全部项加 `research/bench/history/run.sh`）。
- 内存多出的部分有出处（哪次改动、是固定开销还是随数据增长）。
- 全量自测回到 5 分钟左右。
- 虚拟化的每个列表在小窗口、多数据下有截图。

## 不做

- U12（编辑器整篇操作进后台）：第 5 批。
- U18：不动。
- 不去压 AppKit 的建窗口时间。
- 没有基准数字支持的优化。
