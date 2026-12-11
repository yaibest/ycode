# 第 15 批：会话的“代为同意”、ACP 的 `_meta` 映射表

[计划总览](README.md) · 设计：[会话的代为同意](../design/agent/auto-approve.md)（AA1–AA9）、[ACP 的 `_meta`](../design/agent/acp-meta.md)（AM1–AM8）

**状态**：12-11 立项并做完（第 1–5 步）。没做的：AA8（agy 没给出“不可逆”的触发）、agy 的套餐名接到界面、AM6，记在两份设计里。

## 目标

- 人自己的会话也能让 ycode 按“允许一次”代答审批，开关跟着会话走，放在模式块的菜单里单独一节（不画成 agent 的模式）。
- ACP agent 在 `_meta` 里给的东西（agy 的升级原因、套餐，omp 的插话）由一张映射表读出来，驱动只认语义，不为某一家写分支。

## 步骤和闸门

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 设计 | 前置 | 闸门（全部满足才开下一步） |
|---|---|---|---|---|
| 1 | 代答的 core：threads 加 `auto_approve`（schema 35）；`CMD_SET_CONFIG` 拦下 `_auto`、草稿 s4 里的 `_auto`；`yc_permission_auto` 放宽到会话开关；打开时代答正在等的；子会话继承；卡片文字 `core-session-approved`；计数 | AA1、AA3–AA7 | 无 | 单元测试：迁移、`_auto` 不进 `want_config`；`tools/fuzz.sh replay` 通过 |
| 2 | 代答的界面：模式块菜单里的一节、没有模式块时的小开关、模式块上的“代答”标记、打开时确认一次；Claude、Codex 不显示 | AA2 | 1 | 自测 SESSIONAUTO（mock ACP、mock Claude）通过；截图在 900×700 看过 |
| 3 | `acp_meta.c` 的表和只读提示：工具真名改查表；agy 的升级原因显示在卡片上；套餐名 | AM1–AM4、AM7 | 无 | `test_acp_meta`；`fuzz_driver` 加种子、`tools/fuzz.sh 60 fuzz_driver` 无崩溃；mock ACP 声明 agy 风格的 `_meta` 时卡片上有原因 |
| 4 | 插话：`meta_caps` 有 AM_STEER 时 ACP 在一轮进行中发 `session/prompt` | AM5 | 3 | **开工前用真实 omp 核对**（一轮中再发 `session/prompt` 的回复时机、停止时两个请求各回什么），结果写进设计；mock 的 STEER 一类自测通过；真实 omp 跑一次（最便宜的模型、`thinking: off`） |
| 5 | 收尾：AA8 的“不可逆的仍然问我”（等 agy 的 `autoReview` 形状核对过）；文档；**跑一次全量 `tests/run.sh`**，批结束 | AA8、AM6 视情况 | 2、3 | 全量通过；实现说明写进 `docs/agents.md` / `docs/agents-session.md` |

```
1 ──► 2 ──► 5
3 ──► 4 ──► 5
```

## 不做的

- 全局的“所有会话都代答”；代答 `allow_always`；按 agent 记住上次的选择（AA 的“不做的”）。
- AM6 里的追加系统提示、分叉、MCP 立即加载：第 5 步视时间做，做不完记进设计留到以后。

## 进度

| 步 | 状态 |
|---|---|
| 1 | 完成（12-11）：schema 35、`set_auto` / `take_auto`、继承、`agents.stillAsk`、`EV_SUMMARY` 的位；单元测试（迁移和读写）5291 项通过，`tools/fuzz.sh replay` 通过。`_auto` 不进 `want_config` 由 SESSIONAUTO 断言（mock 没收到），没有单独的单元测试（`take_auto` 在 `core.c` 里） |
| 2 | 完成（12-11）：模式菜单里的一节、无模式块时的选择块、卡片 ▾ 里的入口（设计里没有：等审批时看不到输入框）、确认框和“不再提醒”、设置“仍然问我的”；SESSIONAUTO 通过，截图在 900×700 看过 |
| 3 | 完成（12-11）：`acp_meta.c` 的表（工具真名、agy 的审查和套餐、omp 的插话），升级原因显示在卡片和悬停提示上，agy 的 `CommandLine` / `toolSummary`；`test_acp_meta`、`test_tooldetail` 通过（5306 项）；`fuzz_acpmeta` 60 秒 2600 万次、`fuzz_driver` 60 秒、`fuzz_tooldetail` 60 秒 37 万次无崩溃；SESSIONAUTO 加了 `reviewed`；真实 agy 的 REALREVIEW 通过（卡片写着原因和 `$ echo ycode-review`）。套餐名没接界面 |
| 4 | 完成（12-11）：开工前用真实 omp 核对（原请求立刻回 `cancelled`、新请求接手这一轮；停止时两条都 `cancelled`），写进设计；`drv_steer` 和接手逻辑；mock ACP 照 omp 模拟（数据目录有 `mock-acp-steer` 时）；STEER 加了 `acp=1`；`fuzz_driver` 的“再发一条”在运行中改成插话，种子 `acp-steer`，60 秒无崩溃；真实 omp 的 REALSTEER 通过（一轮、插话行、回复 “FINISHED BANANA”；它的命令审批由“代为同意”答掉） |
| 5 | 完成（12-11）：AA8 实测后不做（设计里写了原因）；AM6 留到以后；文档；**全量 `tests/run.sh` 373 项全过**（含 AUTOMODE：bot 的自动模式不再代答问题表单）。**第 15 批完成** |
