# 测试（T）

[设计总览](../README.md) · 计划：[第 1 批](../../plans/01-correctness.md)、[第 3 批](../../plans/03-large-repo-performance.md)

## 问题的核心

“能跑通”不等于“测到了”。A1 是这样漏掉的：场景等 `M.ndiff` 最多 8 秒，等不到也继续；最后断言的 `split=1` 是同一次运行里前一步留下的静态量。自测里 `if (… && yb_now() - at < N) break;` 这种写法很多。

## 条目

| 编号 | 问题 | 做法 | 级 | 量 |
|---|---|---|---|---|
| T1（已做 11-30） | 自测会空过 | 宏 `WAIT_FOR(cond, seconds, "在等什么")`：超时打印 `selftest: gave up waiting for …` 并让整次运行失败。现有的“等不到也继续”全部换掉。每个场景开始时调 `ui_test_reset()`，把各视图的测试计数清零。换完跑一次全量：冒出来的失败场景都按真问题处理 | P0 | 中 |
| T2（已做 11-30） | `YCODE_SELFTEST_REVERT` 没登记在 `tests/run.sh` | 登记。加一条检查：`selftest.c` 里出现的每个 `YCODE_SELFTEST_*` 名字都要在 `run.sh` 里出现（参数类的列白名单） | P1 | 小 |
| T3 | 全量 15–20 分钟，共用代码的回归发现得晚 | `run.sh` 的场景按“各自的数据目录”分组，每组一个后台作业，默认 `JOBS=4`。依赖时间的断言（帧间隔一类）留在串行的一组。目标：全量回到 5 分钟左右 | P1 | 中 |
| T4 | 没有任何 CI | 先做本机的：`make check` = 单元测试 + `check-deps` + `check-cross` + `fuzz.sh replay` + 生成文件的 `--check`，一分钟内；挂成 pre-push 钩子。有机器了再搬到 CI | P1 | 小 |
| T5（已做 12-23：`YCODE_SELFTEST=OFF` 去掉 `ui/test/`，视图里的钩子由链接器去掉，不用逐个包 `#if`） | 测试钩子（`ui_*_test_*`）散在每个视图的生产代码里，随 Release 发布 | 用 `#if YCODE_SELFTEST` 包起来；Release 加 `-DYCODE_SELFTEST=OFF`（见 K10），基准构建保留 | P2 | 小 |
| T6 | 基准不覆盖大仓库和大文档 | [`performance/benchmarks-budgets.md`](../performance/benchmarks-budgets.md) | P1 | 中 |
| T7（已做 11-30） | Linux 的代码从没执行过 | `tools/package-linux.sh` 的镜像里构建后跑 `ycode_unit`。A2 之类的问题在这里拦住 | P1 | 小 |
| T8（已做：`${}` 展开、空闲退出 11-30；缩进的几何断言 12-02（自测 INDENT：画出来的行图标比项目标题的至少右移 `KIT_CHILD_INDENT`）；续接身份由自测 PROFILES 断言（同身份不交接、回到停泊的身份续接、不同身份全量交接），没另写单元测试：`agents.c` 连着驱动和环境，进不了 `ycode_unit`） | 缺的单元测试：`${}` 展开和续接身份；“空闲到期 core 自动退出”；层级缩进只有截图 | 前两个加进 `tests/unit/` 和 `run.sh` 的 core 那组；缩进加几何断言（子行的 x 比组标题大 `KIT_CHILD_INDENT`） | P2 | 小 |

## mock agent 要先补的情形

agent 核心的几条（G1–G3、G8、G11）没有 mock 就只能用真实 agent 验证，动手前先补：

| mock | 缺什么 |
|---|---|
| `mock_codex.py` | 中断（迟到的停止）、回退（`thread/revert` 的成功和失败） |
| `mock_claude.py` | “agent 自己开一轮”（后台任务通知之后）、续接失败（`--resume` 时在 `system/init` 之前退出） |
| 假 git | 变慢（`YCODE_GIT_SLOW`，给工作树取消和退出上限用）、失败两次后成功（给 A5 用） |
| `mock_telegram.py`、`mock_inbox.py`、假 `gh`（`YCODE_GH_CMD`） | bot 各渠道 |

## 规则（写进 `docs/testing.md`）

- 等待超时就是失败。新场景只用 `WAIT_FOR`。
- 断言读的量必须是这个场景自己产生的；跨场景保留的静态量在场景开始时清零。
- 修缺陷时，先让新断言在旧代码上失败一次，再修。
