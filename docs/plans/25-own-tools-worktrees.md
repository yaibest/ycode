# 第 25 批：YCode 自己的工具的显示，和 agent 建的工作树

[计划总览](README.md) · 设计：[YCode 自己的工具](../design/agent/own-tools.md)（OT1–OT12）、[agent 建的工作树](../design/worktree/agent-made.md)（AW1–AW8）

**状态**：2026-12-23 写成设计和计划，同一天开工（分支 `ycode/plan-25`）。第 0 到 6 步和第 8 步做完，同日合进 master；第 7 步可选，没做（回退的确认框写明不包括附带的工作树里的改动）：第 0 步的结果写在两份设计末尾，第 1、2、5 步的实现写在 `docs/ui.md`“YCode 自己的工具的行”、`docs/agents-mcp.md`“一次调用和它那一行”和 `docs/servers.md`，第 6 步的写在 `docs/bots.md` 和 `docs/mobile.md`“YCode 自己的工具”，第 3、4 步的写在 `docs/core.md`“agent 自己建的工作树”、`docs/agents-mcp.md`“`create_worktree`”和 `docs/search-git-terminal.md`“附带的工作树”。

## 目标

- 对话里每一次调用 YCode 的工具，都看得出动了什么，点一下就到那里。
- agent 干到一半建的工作树，不管用什么办法建的，都看得到是哪个会话的、改了什么，删会话时不会被忘掉。

## 步骤和闸门

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 设计 | 前置 | 闸门（全部满足才开下一步） |
|---|---|---|---|---|
| 0 | 核对：Codex 沙箱里附带的工作树能不能写；进入工作树的询问从哪里来、完全访问时问不问；从一个工作树换到另一个；Claude 子 agent 的调用编号；ACP 的参数是否一致 | 两份设计的“没有验证的假设” | 无 | 每一项有结果，写回设计 |
| 1 | 先修的显示错误：误画的派活卡片、派活被折叠、排队中的报告、报告的标题、Codex 的 JSON 外壳、拆开工具名 | OT1 | 无 | 单元测试；自测 OWNTOOLS 的这几项；现有的 MCP、REPORT 照过 |
| 2 | `own` 和对应；会话类工具的行；右侧面板；派活卡片；列表 | OT2–OT7 | 1 | OWNTOOLS 全部；`fuzz_owntool` 60 秒；真实 Claude 和 Codex 各一次；小窗口、50 个会话看过截图 |
| 3 | 工作树的归属改成看登记；关联表；发现；卡片；Git 视图和输入框 | AW2–AW5 | 0；**用户定了第 2、3 条** | WTFOUND、WTENTER、WTOWNER；原有的工作树自测照过；一轮结束多花的时间量过 |
| 4 | `create_worktree`；`start_thread` 用已有的工作树；删除会话时一并列出 | AW1、AW6 | 3；**用户定了第 1 条** | WTTOOL、WTTOOLFAIL、WTKIDS；真实 Claude 和 Codex 各建一个并提交 |
| 5 | 审批卡片、服务器的工具、反过来的链接 | OT8、OT10、OT11 | 2 | 每种审批卡片看过截图；没画进卡片的参数都列得出来；SRVEXEC 照过 |
| 6 | bot 的工具、手机 | OT9、OT12 | 2 | bot 的自测照过；手机上点会话类的行能进那个会话 |
| 7 | 可选：每轮快照覆盖附带的工作树 | AW7 | 4，用户点头 | 大仓库上每轮多花的时间在预算内 |
| 8 | 收尾：文档、全量自测、fuzz、交叉检查 | — | 前面做了的 | 全量通过 |

```
1 ──► 2 ──┬──► 5 ──┐
          └──► 6 ──┤
0 ──► 3 ──► 4 ─────┴──► 8
```

第 1、2 步和第 3、4 步互不依赖，先后都行。工作树卡片（第 3 步）里跳转到会话的部分，等第 2 步做完再接。

## 每一步动哪里

| 步 | 主要文件 |
|---|---|
| 1 | `ui/views/chat.c`、`msgcard.c`；YAgent 的 `drv/codex.c` |
| 2 | `core/mcp/mcp.c`、`core/state.c`；`client/owntool.c`（新）；`ui/views/chat.c`（工具行的部分已经很大，新的行放进 `ui/views/ownrow.c`）；`tests/fuzz/` |
| 3 | `core/git/gitrepos.c`、`worktree.c`、`core/git/wtfound.c`（新）、`core/store.c`（schema 40）、`core/state.c` 的 root；YAgent 的 `drv/claude.c`；`ui/views/gitview.c`、输入框 |
| 4 | `core/git/worktree.c`（创建流程拆成两半）、`core/mcp/mcp.c`；删除会话的对话框 |
| 5 | `ui/views/toolview.c`、`serversview.c`；文件窗口带路径打开 |
| 6 | `ui/views/botcards.c`；`src/client/views.c`、`apps/` |
| 8 | `docs/agents-mcp.md`、`docs/core.md`、`docs/ui.md`、`docs/search-git-terminal.md` |

## 风险

| 风险 | 怎么办 |
|---|---|
| CLI 升级后不再给调用编号 | 退回按参数对，再不行用通用的行；自测里数对上的次数 |
| 拆创建流程时弄坏会话开始时的创建 | 先拆、不加功能，原有的 WTCREATE、WTFAIL、WTCANCEL、WTSETUP 全过，再加工具 |
| 把工作树归给了错的会话 | 说不准就不归；WTFOUND 里有两个会话同时跑的情况 |
| agent 不用这个工具 | 第 3 步先做，不靠 agent 配合 |
| 每轮多跑 git，大仓库变慢 | `git worktree list` 不扫工作区；闸门里量 |

## 和别的批

不依赖第 24 批。schema 40 如果被别的批先用了，就往后顺延。
