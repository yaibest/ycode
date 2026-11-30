# 第 4 批：agent 核心第二阶段和工作树

[计划总览](README.md) · 前置：[第 2 批](02-reclaim-deadlines.md)（`origin`、权限封顶、工作树第 1、2 步）

## 目标

- 换 agent、续接失败、回退这三件事在任何 agent 上都有体面的结果。
- agent 启动的会话做完会自己回来报告，停止和删除会传递。
- 工作树从“只能建”变成完整的一圈：选起点、带改动、在界面上管、把结果拿回来。

## 范围

### 4a 交接和回退

| 条目 | 内容 | 设计 |
|---|---|---|
| G22、G23、G24 | 交接文本第二版：按条目选、账本、`read_thread` 翻页 | [handoff](../design/agent/handoff.md) |
| G28 | 用交接做通用回退 | 同上 |
| G25、G26、G27 | 预算按窗口；用户能看交接全文；围栏 | 同上 |

### 4b 多 agent

| 条目 | 内容 | 设计 |
|---|---|---|
| G41、G42、G43 | 完成时唤醒；等待缩短；结果里有分支和改动摘要 | [multi-agent](../design/agent/multi-agent.md) |
| G44、G46 | 停止和删除传递；全局并发上限 | 同上 |

### 4c 工作树第 3–5 步

| 步 | 内容 | 设计 |
|---|---|---|
| 3 | 起点和获取；带上未提交的改动；`.worktreeinclude`；分支名 | [创建](../design/worktree/model-create.md) |
| 4 | “在哪里运行”的选择块；在已有工作树上开会话；Git 视图行的状态和动作；设置 | [界面](../design/worktree/bring-back-ui.md) |
| 5 | 应用到项目目录；更新到基线；冲突预判；A11 | 同上、[defects](../design/stability/defects.md) |

有空就做：G10、G11（先补 mock）、G13、G14（能力位）、G47、G48、G50、G51、G61、G62、G15、G29、G52、A9。

## 顺序

1. 4a：G22 → G23 → G24 → G28 → G25–G27（都在 `handoff.c`，纯函数，先写 `test_handoff` 的用例）。
2. 4b：G41（合并函数做成 bot 也能用的）→ G42 → G43 → G44 → G46。
3. 4c：第 3 步 → 第 4 步 → 第 5 步。

4a、4b、4c 三条线互不依赖，可以穿插；G43 的结果里要分支信息，放在 4c 第 3 步之后更省事。

## 完成标准

- 长会话换 agent：第一条用户消息在交接里；被省略的条目能用 `read_thread` 取回。
- ACP agent 的会话能“回到这里（重新开始会话）”。
- agent 启动一个会话后结束这一轮，子会话完成时发起者被自动唤醒，报告里有分支和改动摘要。
- 停止发起者时确认框列出它启动的会话。
- 工作树：WTBASE、WTCARRY、WTINCLUDE、WTPICK、WTLIST、WTAPPLY、WTUPDATE、REVERTSHARED 通过；30 个工作树时 git 进程数有上限。
- 全量自测、`fuzz.sh replay`、`fuzz.sh 60`（`.worktreeinclude` 的解析）通过。

## 不做

- 工作树第 6 步（setup、存储页、自动清理）：第 7 批。
- `send_to_thread`、放宽嵌套深度、G49（子会话的提问转给发起者）。
- 把已有会话移进工作树、快速检出。
