# 第 2 批：回收、截止、错误

[计划总览](README.md) · 前置：[第 1 批](01-correctness.md)

## 目标

删得干净、退得出去、失败看得见。agent 侧把“换 agent 一点就生效”和“关系只在内存里”这两个 P0 做掉，并补上超时。

## 范围

### 2a 问题清单

| 条目 | 内容 | 设计 |
|---|---|---|
| 工作树第 2 步、B1、B2 | 删除和恢复；checkpoint ref 随会话删 | [worktree 删除](../design/worktree/delete-restore.md)、[reclaim-limits](../design/stability/reclaim-limits.md) |
| A4、A5 | git 失败是错误不是空；暂时性错误退避重试 | [defects](../design/stability/defects.md) |
| A6 | `yc_write_atomic` | 同上 |
| B3、B4 | 资源键满时淘汰；去掉通知记录表 | [reclaim-limits](../design/stability/reclaim-limits.md) |
| B7、B8、B9 | 队列上限和背压；断开门槛；子线程按需发 | 同上 |
| C3、C4、C5、C6 | 附件离开 loop；退出 2 秒上限；网络 git 可取消、NET 放宽；哈希离开 loop | [loop-deadlines](../design/stability/loop-deadlines.md) |
| T8 | 缺的单元测试 | [testing](../design/stability/testing.md) |
| D1 | 文档里不属实的（D3 已做：`research/`、design、plans 进版本管理） | [docs-structure](../design/product/docs-structure.md) |

### 2b agent

| 条目 | 内容 | 设计 |
|---|---|---|
| G20、G21 | 换 agent 改成意向，发送时生效；回退只限切换之前的轮次 | [handoff](../design/agent/handoff.md) |
| G40、G45 | `threads.origin`；权限继承并封顶 | [multi-agent](../design/agent/multi-agent.md) |
| G5、G6、G9、G12、G8 | 请求超时；开会话失败复位；`yc_agent_gone`；管道 2 秒；回退状态落盘 | [driver-turn](../design/agent/driver-turn.md) |

### 有空就做（同一批里的小条目）

A7、A8、A10、B5、B6、B10、B12。

## 顺序

1. A4 → A5（后面的工作树列表和清理都依赖“失败是错误”）。
2. 工作树第 2 步（带 B1）。
3. C4、C5、C6、C3。
4. B3、B4、B7、B8、B9、A6。
5. G20 + G21 → G40 + G45 → G5、G6、G9、G12、G8。
6. D1、T8，小条目。

2a 和 2b 之间没有依赖，可以穿插。

## 完成标准

- 删除一个带工作树的会话后：工作树目录、checkpoint ref 不在；分支按规则在或不在；快照 ref 在。
- 假 push 睡 30 秒时，退出在 3 秒内。
- 假 git 超时：界面保留旧数据并标过期，之后自动恢复。
- 换 agent 后不发消息再换回：没有交接前言，回退仍然可用。
- 重启 core 后，被启动的会话仍然不能再启动别人。
- 全量自测、`fuzz.sh replay` 通过；新加的上限都能在 `queues` 行里看到计数。

## 不做

- 完成时唤醒（G41 起）、交接文本第二版：第 4 批。
- 工作树的起点选择、`.worktreeinclude`、界面：第 4 批。
- C7、C8：第 3、7 批。
