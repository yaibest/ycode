# 更多 CLI 的多账号（AC1–AC9）

[设计总览](../README.md) · 计划：[第 28 批](../../plans/28-accounts.md) · 现在的实现：[`docs/agents-accounts.md`](../../agents-accounts.md) · 调研（只在本地）：`research/ycode-agent多账号调研.html`

2026-12-25 写。现在只有 Claude Code 和 Codex 能加账号。这份设计先修 Claude 换账号的两个问题，再让 Antigravity（agy）和 Grok 也能加账号，并让以后每加一个 CLI 只需要多一行表。

边界不变：只启动用户装的、未经修改的 CLI；登录由 CLI 自己做；ycode 不读、不存、不搬它们的登录凭据；不在额度用完时自动换账号。

## 实测（12-25，macOS，都在临时目录里，没有发过真实请求）

| 试的 | 结果 |
|---|---|
| Claude 2.1.355，设了 `CLAUDE_CONFIG_DIR` | `~/.claude/CLAUDE.md` 和 `~/.claude/rules` **不再加载**；不设时加载 |
| 同上，配置目录里的 `CLAUDE.md` 写 `@~/.claude/CLAUDE.md`，`rules` 链到 `~/.claude/rules` | 两样都加载（直接把 `CLAUDE.md` 做成链接也行） |
| Claude 用另一个 API key 续接同一会话 | 没有被拦。更新日志（2.1.341、2.1.348）说会拦的是换了账号、或从套餐换到 API key，而且在逐步放开；**这两种没有复现** |
| 给 Claude 一个它不认识的参数 | 直接报错退出，所以旧版本不能带 `--allow-account-switch` |
| `agy acp --gemini-dir=<新目录>` | **仍是原来的账号**：登录在 macOS 钥匙串里，不跟目录走 |
| 同上，加 `AGY_CLI_FORCE_FILE_TOKEN_STORAGE=1` | 未登录，登录改存在这个目录里：隔离成功。这个变量**没有写进 agy 的文档** |
| `HOME=<新目录>` 加上面的变量，`agy usage --json` | 未登录：隔离成功。这条命令不认 `--gemini-dir` |
| `GROK_HOME=<新目录>`（1.0.92） | 未登录：隔离成功 |
| 未登录时 `agy -p /usage` | 自己开始登录，等 60 秒才退出；`agy usage --json` 立刻说没登录，所以账号用后者 |
| 未登录时 `grok usage --json` | 只说这里还看不到用量，不说没登录，所以不能拿它判断登录状态 |

还没有任何一个 CLI 用两个真实账号同时跑过；Windows 和 Linux 没试。

## AC1 Claude：换账号后能接着聊

- 同一会话换账号靠共用会话目录和 `--resume`。CLI 开始拦“另一个账号的会话”以后，这一步会失败。
- 用户在 YCode 里亲手换过账号的会话，启动时带环境变量 `CLAUDE_CODE_DISABLE_ACCOUNT_DIALOG=1`。用变量不用参数，因为旧版本遇到不认识的参数会退出。
- 没有在 YCode 里换过的会话不带：账号可能是在别处变的，这时该让人知道。显示 CLI 的原话，给一个“仍用现在的账号继续”的按钮，点了才带上变量重启。
- “换过”记在会话上，重启应用后仍然有效。

## AC2 Claude：账号也读全局说明

- 加账号时，文件夹里没有 `CLAUDE.md` 就写一个，内容是 `@~/.claude/CLAUDE.md`；没有 `rules` 就链到 `~/.claude/rules`（那边有才链）。已有的文件一律不动。
- 加账号的对话框里有一个勾选“使用我的全局说明”，默认勾上。
- 以前加的账号：账号那一行提示“没有读你的全局说明”，点“加上”才写。不自动改用户的文件夹。
- `~/.claude` 里的设置、技能、命令本来就不跟过去，这次不改。

## AC3 一张表描述每个 CLI 怎么隔离

`src/core/agent/isolate.c`，每个 CLI 一行，代替现在散在各处的“是 Claude 还是 Codex”：

| 字段 | Claude Code | Codex | Antigravity | Grok |
|---|---|---|---|---|
| 目录怎么给 | `CLAUDE_CONFIG_DIR` | `CODEX_HOME` | `--gemini-dir=<账号>/.gemini` | `GROK_HOME` |
| 另加的环境 | | | `AGY_CLI_FORCE_FILE_TOKEN_STORAGE=1` | |
| 要去掉的环境 | 现有的 `CLAUDE_ROUTING` | 现有的 `CODEX_ROUTING` | `GEMINI_API_KEY`、`GOOGLE_API_KEY`、`AGY_ACCOUNT` 等 | `GROK_HOME`、`XAI_API_KEY`、`GROK_LEADER_SOCKET` |
| 登录 | 现有 | 现有 | `agy login --no-browser` | `grok login`，远程用 `--device-auth` |
| 查状态 | 现有 | 现有 | `agy login --status` | `grok models` |
| 会话以外的命令的环境 | 同上 | 同上 | `HOME=<账号>` 加上面的变量 | 同上 |
| 会话目录能共用 | 能 | 能 | 先不共用 | 先不共用 |

- 一个 agent 用哪一行：`agents.json` 里写了 `cli` 就用它；否则 Claude、Codex 按驱动，其他按程序名，都认不出时沿用 `base` 的。不按内置条目的 id 查：用户给同一个 CLI 另写一个路径时，它照样能加账号。
- `agents.json` 的格式不变，仍是 `base` 加 `home`。目录参数在启动时拼进命令行，不写进 `args`。
- agy 的账号目录里再套一层 `.gemini`，这样会话用的 `--gemini-dir` 和查额度用的 `HOME` 指向同一份登录。会话进程不改 `HOME`，否则 git、ssh 和工具链都找不到用户的配置。

## AC4 加账号之前先确认隔离有效

agy 靠的是没写进文档的变量，哪天失效了，新账号会悄悄用上原来的账号。所以：

- 用一个全新的空目录启动，看它是不是“未登录”。**空目录却显示已登录，就是没隔离住**：不加这个账号，写明原因。
- 会话和命令（登录、额度）用的目录不是同一种给法，所以两样都试：`acp` 开会话、`login --status`。
- 结果按程序（真实路径、大小、修改时间）记在内存里，每次启动 core、每次升级后第一次用账号前再查一次，约 1–3 秒，等着它的消息随后自己继续。没通过时账号不能启动会话、不查状态和额度、不登录，也不退回默认账号。
- Claude 和 Codex 的变量有文档，不查。

## AC5 登录、状态、退出

- 和 Claude、Codex 在同一个地方：供应商页订阅卡片里的账号行，沿用 `login.c` 的状态和 `EV_AGENT_AUTH`。
- **登录**：把 CLI 自己的登录命令作为子进程运行，它打印的链接、验证码显示在账号那一行下面。agy 用 `agy login --no-browser`：打印链接，再从标准输入读网页给的验证码，和 Claude 的登录是同一种样子。Grok 用 `grok login --device-auth`：打印链接和要核对的码，然后自己等结果。已有的“复制登录命令”照旧在，登录走不通时粘到终端里跑。
- **状态**：`agy login --status`（退出码 0 是已登录，那一行里有邮箱）；`grok models`（未登录时第一行是 “You are not authenticated.”）。两条都不发请求给模型，也不会留下空会话。打开供应商页、登录结束和用户点刷新时查。
- **邮箱**：CLI 自己报了才显示，不去读它的登录文件；没有就显示用户起的名字。
- **退出**：Grok 用 `grok logout`。agy 有 `agy logout`，但没试过它在账号的 `HOME` 下会不会连钥匙串里的默认登录一起清掉。核对过（先征得用户同意，因为可能要重新登录）才放退出按钮，否则写明怎么在终端里退出。

## AC6 Grok 作为内置 agent

- 内置条目 `grok`，命令 `grok agent --no-leader stdio`，ACP 驱动。`--no-leader` 让每个会话有自己的进程：后台共用的那个进程默认监听 `~/.grok/leader.sock`，没有确认它会不会跟着 `GROK_HOME` 走，两个账号不能共用它。
- 权限模式、模型、思考强度都用它自己报的，不另写。完全访问的参数核对过再填。

## AC7 换账号

- agy 和 Grok 先按“换 agent”处理：带交接，不续接原会话。续接身份现在就是每个档案各一个，不用改。
- 以后核对过两个账号能读同一份会话，再在表里打开共用。

## AC8 额度和用量

- **agy 的额度**：现在的做法是去掉命令末尾的 `acp` 再接上查询参数，账号的 `--gemini-dir` 会让它失效。改成从表里取程序名和环境，不从启动会话的命令行里减。
- **Grok 的额度**：`grok usage --json` 说需要它的后台服务，登录后能不能直接查还没有确认。能查就加一个解析（带 fuzz），不能查就不显示。
- **用量统计**：加上每个 agy 账号的 `<账号>/.gemini/antigravity*/conversations`。Grok 的会话记录是什么格式没有看过，这批不做。

## AC9 以后每加一个 CLI

加一行表，加一个假的 CLI 场景，再做三项核对：空目录是不是未登录；登录后重启还在不在；默认账号有没有受影响。条款不允许多账号或不允许第三方程序启动的不加（名单和依据在调研报告里）。

## 不做的

- 额度用完自动换账号；多人共用账号。
- 复制、导入或读取 CLI 的登录凭据。
- omp：它自己管理几十家供应商和每家的多个账号，不需要按目录隔离。要做的是列出它的账号、从窗口里登录、选优先用哪个（`/session pin`，是优先，不是锁定），和这里没有依赖，另外排。
