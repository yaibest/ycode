# 会话的“代为同意”（AA1–AA9）

[设计总览](../README.md) · [ACP 的 `_meta`](acp-meta.md) · [pi 驱动](pi.md) · [J51 bot 的自动模式](../roles/chain.md)

2026-12-11 定方向。**进度**：12-11 做了第 15 批第 1、2 步（`docs/agents-session.md` 的“会话的 YCode 代为同意”）；AA8 没做：12-11 用真实 agy 试过，`auto` 模式下两次删除都直接放行，`accept-edits` 下只见到 `default_fallback` 一种触发，没见过表示“不可逆”的，所以“不可逆的仍然问我”无从判断，先不做。和下面不同的地方：开关随 `EV_SUMMARY` 的 base 发（不占 `EV_THREAD`）；等审批时输入框被卡片占着，卡片的 ▾ 里也加了“以后由 YCode 代为同意”；“仍要问的”是设置里的一行文字，逗号隔开；Claude、Codex 之外 pi 也不提供（它不问权限）；顺带修了 bot 自动模式会代答表单单选题的问题。依据：读 `core.c` 的 `yc_permission_auto`、`state.c` 的 `yc_ev_permission`、`composer.c` 的 `config_pickers` / `choices_menu`、`CMD_SET_CONFIG` 的处理；本机 agy 1.5.28 `agy acp` 的 `initialize` + `session/new`（没发提示）。

人自己的会话也能开“ycode 代为同意”：agent 来问权限时，由 ycode 按“允许一次”替人答。开关**跟着会话走**，放在输入框底部模式块的菜单里，和 agent 的模式在同一个菜单、但分开的一节。它是 J51（bot 的自动模式）的推广：判断和代答的代码是同一份，只是“谁开的”多了一种。

## 定下来的（12-11，用户）

| 问题 | 定的 | 在哪 |
|---|---|---|
| 开关的范围 | 每个会话自己的，不是全局设置 | AA1、AA3 |
| 放在哪 | 会话里能选权限的地方：模式块的菜单里插一项 | AA2 |

## 现状

- `yc_ev_permission` 建好审批条目后依次试 `yc_permission_named`（J11）和 `yc_permission_auto`（J51）。后者只在 `yc_autos_chain_bot` 认出“这是某个开了自动模式的 bot 的运行链”时代答：选 `kind == allow_once` 的那一项，过 `yc_bot_still_ask`（“仍要问的”），卡片写 `core-auto-approved`，`yc_autos_approved` 计数。
- 没有选项可选“允许”的（问人的问题）不代答；没人答的由 J52 到时拒绝。
- **agy 并不是没有自动放行**：1.5.28 的 `session/new` 报告四个模式 `default`、`accept-edits`、`auto`（“Approve edits and safe commands; ask before irreversible actions.”）、`plan`。它缺的是“全部放行”：只有启动参数 `--dangerously-skip-permissions`（`agy` 和 `agy acp` 都有），会话中途切不过去。见 AA8。

## AA1 是什么，不是什么

- **是**：ycode 在这个会话里替人点“允许一次”。审批照样进对话，卡片上写明是 ycode 代答的。
- **不是** agent 的权限模式：不改 agent 的模式，agent 仍然认为自己在“会问”的模式里。所以界面上不能把它画成模式的一个选项（CLAUDE.md：“按用户设置自动应答审批可以，但不把它展示成一种原生模式”）。AA2 的做法是同一个菜单、分开的一节、写明是 ycode 做的。
- 权限模式的上限（G45、J1 的“最多允许”）不变：代答只答在上限之内会被问到的请求。

## AA2 界面：模式块菜单里的一节

```
模式
  ✓ Default
    Accept edits
    Auto
    Plan
  ─────────────
  ☐ ycode 代为同意        agent 问权限时由 ycode 选“允许一次”
```

- `composer.c` 的 `config_pickers` 给 `category == "mode"` 的那一块，在 `choices_menu` 之后加 `kit_menu_separator` 和一个带勾的项（kit 的 `kit_menu_item` 的 `.checked`），说明放在 `.shortcut` 位置或下一行灰字。文案进 `.ftl`。
- 开着时，模式块的文字后面加一个标记：“Auto · 代答”（`kit_chip` 的 label 拼起来，或加一个小图标），不打开菜单也看得出。会话列表那一行、标题栏状态不另加（同一时刻一个入口一次）。
- **没有模式块的 agent**（ACP agent 没报告 `mode` 类的选项）：在输入框底部单独放一个小开关块（同一个 kit 部件），位置和模式块相同。
- **自带“全部放行”的 agent 不显示这一项**：Claude（`bypassPermissions`）、Codex（`approvalPolicy: never`），用它们自己的模式。判断按驱动（`t->driver->id`），不按名字猜。
- 草稿上也能勾，发出第一条时随 `CMD_NEW_THREAD` 的 s4 带过去（键 `_auto`，见 AA3）。
- 打开时确认一次（`kit_dialog`）：写明“这个会话里，权限模式允许范围内的请求都不再问你；当前模式是 X”。同一个会话再开不再问。确认对话框里给一个“不再提醒”（存进设置）。

## AA3 存在哪：线程上的一列

- `threads` 加列 `auto_approve INTEGER NOT NULL DEFAULT 0`（schema 35），`yc_thread.auto_approve`，随线程事件发给 UI（`EV_THREAD` 现有的位，或摘要里一个 bit）。
- 不放进 `want_config`：`want_config` 是“会话开始前做的选择，agent 报告了就取走”（`apply_wanted` / `yc_want_take`），代答不是 agent 的选项，语义对不上，也会被换 agent、交接的路径当成 agent 的选项搬来搬去。
- 改动走 `CMD_SET_CONFIG`，id 是保留的 `_auto`：在 `core.c` 的处理里、调驱动之前拦下（和角色上限 `yc_role_mode_allowed` 同一处），写列、发事件，**不交给驱动**。草稿 s4 里的 `_auto` 在 `yc_new_thread` 里同样摘出来。
- **每个新会话默认关，不进“选择记忆”**（`agent_prefs`）。这是放宽安全的开关，不应因为上次开过就悄悄开着。
- 换 agent（G20）、交接、限额后续跑：沿用线程上的值；换过去的 agent 自带全部放行时（AA2 的规则）照样存着，只是不显示、不生效。

## AA4 代答的判断

`yc_permission_auto` 的入口条件从“bot 的运行链”放宽为“运行链 **或** `t->auto_approve`”，其余不变：

1. 有 `allow_once` 才代答；只有 `allow_always` 的**不选它**（它会把放行规则永久写进 agent 自己的配置，比如 agy 的 `~/.gemini/config`，等于 ycode 替人改了 CLI 的设置），照常问人。
2. 问人的问题（`yc_ev_question` 的表单、没有“允许”可选的）不代答。
3. “仍要问的”：bot 的运行链用 bot 自己的列表（J51）；人自己的会话用设置里一份全局列表（`agents.stillAsk`，同样最多 32 行、每行 200 字节，存时收拾）。说明照 J51 照实写：方便拦下常见写法，挡不住有意绕开的。
4. 角色的上限：会话有角色时，`yc_role_mode_allowed` 不允许的不开（AA3 拦下时就拒绝，toast `core-role-mode-ceiling`）。
5. 卡片文字分两种：bot 的仍是“自动模式代为同意”，会话开关的是“ycode 代为同意”（新的 `core-session-approved`）。

## AA5 开的那一刻

- 打开时，这个会话里**正在等**的审批立刻按 AA4 过一遍（在 `CMD_SET_CONFIG` 的处理里遍历 `t->pending` 的条目）。人这时打开，意思就是“放行吧”。
- 关掉只影响之后的请求，已经代答的不撤回。

## AA6 子会话

- 这个会话用 `start_thread` 派出去的子会话（`origin == t->id`）建立时照抄 `auto_approve`，和 J51 的 `auto_ok` 一样。否则子会话会停在审批上，由 J52 到时拒绝。
- 子会话自己可以再关掉；关掉不影响父会话。
- Claude 的子 agent 在同一个进程里，审批本来就走父会话，不需要另外处理。

## AA7 看得见、数得出

- 线程上记代答次数（内存里的计数，`yc_thread.auto_approved`），标题栏模式块的悬停提示里写“已代答 N 次”。
- 计数也进自测断言。

## AA8 agy：先用它自己的，再补“完全访问”

**2026-12-23 做了启动参数这一半**（第 21 批第 1 步）：`agents.json` 的 `full_arg`，在模式列表里多出“完全访问”，见 [`docs/bots.md`](../../bots.md) 的“第 21 批第 1 步”。

- agy 的 `auto` 模式本身就是“安全的自动放行、不可逆的才问”。和 AA 合起来是“agy 放行安全的，ycode 答它升级上来的”。
- agy 在 `auto` / `accept-edits` 下给 `tool_call` 和 `session/request_permission` 带 `_meta.antigravity.autoReview`（升级的原因，`initialize` 里 `agentCapabilities._meta.antigravity.autoReview: true` 声明），经 [ACP 的 `_meta` 层](acp-meta.md) 读出来：卡片上显示原因；AA2 的菜单里在代答下面加一个子选项“不可逆的操作仍然问我”（原因里标了不可逆的不代答）。**字段的具体形状要真跑一轮核对**，没核对前不做这个子选项。
- **“完全访问”作为 agy 的一个模式**（可选，排在后面）：选它时，等这一轮结束，带 `--dangerously-skip-permissions` 重启这个线程的 `agy acp` 进程，再 `session/resume` 接上（agy 声明了 `sessionCapabilities.resume`，`drv/acp.c` 的 `open_session` 已有这条路）。每个线程一个进程，参数只影响这一个线程。这是 CLI 原生的开关，列成模式不违反“能力如实声明”。不能像 Claude 那样一律带着启动：agy 没有“只允许切换”的参数，带上就是全部放行。

## AA9 测试

- 自测 SESSIONAUTO（mock-acp 和 mock-claude 各一次）：草稿勾上代答发出 → 写文件的审批被代答、卡片写着；中途关掉 → 下一个照常问；打开时正在等的那个立刻被答；“仍要问的”命中的不答；子会话继承。截图 `session-auto-menu`（900×700）、`session-auto-card`。
- Claude 会话的菜单里没有这一项（AA2），断言。
- `tests/unit/`：`_auto` 从 s4 摘出、不进 `want_config`；schema 35 的迁移。

## 不做的

- 不做全局的“所有会话都代答”。
- 不代答 `allow_always`，不替人改 CLI 的权限配置。
- 不按 agent 记住上次的选择。
