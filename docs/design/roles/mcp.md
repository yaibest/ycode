# MCP 管理（J40–J47）

[设计总览](../README.md) · 计划：[第 8 批](../../plans/08-roles.md)· 同组：[角色](roles.md)、[调度](dispatch.md)、[技能](skills.md)、[依据](basis.md)

## 现状

- ycode 只把**自己的** MCP 服务交给 agent：Claude 用 `--mcp-config`，Codex 用 `-c mcp_servers.ycode.*`；ACP 发的是空数组（F6）。见 [docs/agents-mcp.md](../../agents-mcp.md)。
- 用户自己的 MCP 服务器，由各个 CLI 从它们自己的配置里加载，ycode 看不到。

**原则**（三家都是这样做的，见[依据](basis.md)）：**ycode 不写 CLI 自己的配置文件**，只在每次启动会话时注入。这样每个角色可以各带各的 MCP，也符合“未经修改的 CLI”。

## J40 三种来源

| 来源 | ycode 能做什么 |
|---|---|
| **CLI 自己配的** | 只读显示，可以导入（J46）。Claude：`<CLAUDE_CONFIG_DIR>/.claude.json`（默认 `~/.claude.json`）里的 `mcpServers` 和按项目的 `projects[路径].mcpServers`。Codex：用 app-server 的 `config/read` 读，不自己解析 TOML。每个档案各读各的 |
| **ycode 的库** | 增、删、改、停用。存在 `<数据目录>/mcp.json`，0600。字段：`name`、`transport`（`stdio` 或 `http`）、`command`、`args`、`env`、`url`、`headers`、`enabled`。值里可以写 `${变量}`，从登录 shell 的环境里取。**密钥的规矩同 `agents.json`**：不进命令行参数、数据库、日志和发给窗口的消息，窗口只拿到提示 |
| **仓库里的 `.mcp.json`** | CLI 自己会读（Claude）。只显示出来，并标明“来自仓库”。添加项目时的工作区信任已经覆盖了“agent 会执行项目里的 MCP 服务器” |

- **重复检测**（Cindy 的做法）：ycode 库里的某一项，和 CLI 自己配的某一项指向同一个地址或同一条命令时，不再注入，并标明“已在 Claude 自己的配置里”。
- stdio 和 http 两种都要。Cindy 不支持 stdio，是因为它自己的桥接方式有限制；Codex 本身能配 stdio 服务器。

## J41 注入（按会话）

| agent | 怎么注入 | 密钥怎么交 |
|---|---|---|
| Claude | 再加一个 `--mcp-config` 文件，0600，放在数据目录里，只写这个会话要用的 ycode 服务器。在启动 agent 的线程池任务里写，不在 loop 上写（G52） | 在这个 0600 的文件里 |
| Codex | `thread/start` 的 `config.mcp_servers.<名字>`，经 stdin 发过去，不放在命令行上 | http 用 `bearer_token_env_var`，值放进 agent 进程的环境，和 ycode 自己的令牌一样；stdio 用它的 `env` |
| ACP | `session/new` 的 `mcpServers`。stdio 总是可以；http 只在 agent 的 `initialize` 声明了 `mcpCapabilities.http` 时才给。**F6 就在这里一起做** | 在 stdio 的 `env` 和 http 的 `headers` 里，经 stdin |

- 每个会话最多注入 `MCP_INJECT_MAX`（32）个，多出来的不注入，设置页标明。
- Codex 那一条开工时要验证两点：按线程的 `config` 里写 `mcp_servers` 确实生效，而且不会被写回 `config.toml`。

## J42 状态

- **来源是正在跑的会话**：
  - Claude：stream-json 的控制请求 `mcp_status`。2.1.319 的程序里有这个名字，返回的形状开工时验证。
  - Codex：`mcpServerStatus/list`（连接状态、鉴权状态、工具），以及 `mcpServer/startupStatus/updated`。
  - ACP：没有。
- 做成资源 `RK_MCPSTATUS:<线程>`，每个线程最多 64 项。MCP 页上显示每个服务器“最近一次在哪个会话里看到的状态”，并写明是什么时候看到的，不冒充实时状态。
- “测试连接”要让 ycode 自己当 MCP 客户端（stdio 和 HTTP 两种），还要为它写 fuzz target，放到以后。

## J43 停用（按会话）

| 停用什么 | 怎么做 |
|---|---|
| ycode 库里的 | 不注入就行 |
| CLI 自己配的 | Claude：控制请求 `mcp_toggle`，只对这次会话生效（**开工时验证**）。Codex：按线程的 `config` 写 `mcp_servers.<名字>.enabled = false`（Orca、Cindy 的做法）。ACP：做不到，如实说明 |

要**永久**改 CLI 自己的配置：

- Codex：走它自己的接口 `config/batchWrite`（Orca 的做法）；
- Claude：在编辑器里打开它的文件（Orca 的做法）。ycode 不直接写 `~/.claude.json`，因为 Claude 自己一直在改写这个文件，会抢着写。

## J44 按角色限定

- 角色的 `mcp`（[角色](roles.md) J1）是白名单：注入的 ycode 服务器只有白名单里的那些。
- CLI 自己配的服务器默认照常继承。角色设了 `mcp_only`（只用这些）时：
  - Claude 加 `--strict-mcp-config`；
  - Codex 对 `config/read` 读到的其余服务器，在按线程的 `config` 里写 `enabled = false`；
  - ACP 只给白名单里的那些。
- **ycode 自己的 MCP 服务（调度要用的那几个工具）不受白名单影响**：它是否出现，由 `agents.ycodeTools` 和[调度](dispatch.md) J13 的开关决定。

## J45 需要 OAuth 的 MCP

- ycode 不碰也不存 OAuth 凭据（CLAUDE.md）。
- Codex：调用 `mcpServer/oauth/login`（t3code 的做法），拿到的地址交给你自己打开，和 Codex 账号登录一样，窗口不自动打开。
- Claude：stream-json 里没有可以驱动的登录流程，MCP 页上提示“在终端里用 `claude` 的 `/mcp` 登录”。

## J46 导入

- “导入到 ycode”：把 CLI 自己配的某个服务器复制进 ycode 的库，密钥一起放进 0600 的 `mcp.json`。原来那一项不动；重复检测（J40）会避免同一个服务器加载两次。
- `~/.claude.json` 可能有好几 MB：在 IO 车道上读，最多读 16 MB，超出时说明读不了；只取 `mcpServers` 那几个键。
- Codex 的配置从 `config/read` 的答复里取。
- **两种都是解析外部输入，要有 `fuzz_mcpimport`。**

## J47 上限和不做的

| 常量 | 值 | 到上限时 |
|---|---|---|
| `MCP_LIB_MAX` | 64 个服务器 | 拒绝新加 |
| `MCP_INJECT_MAX` | 每个会话 32 个 | 多出来的不注入，标明 |
| 一个 header 或环境变量的值 | 8 KB | 拒绝保存 |
| 每个线程的状态项 | 64 项 | 多出来的不列 |

不做：MCP 市场；按项目的 ycode 库（第一版只有全局的一份，加上角色的白名单）；MCP Apps 的渲染（t3code、Cindy 都有，ycode 不做 WebView）。

## 实测（2026-12-01，Claude Code 2.1.319、codex-cli 0.172.0）

- **Claude**：第二个 `--mcp-config` 生效，服务器的 `env` 传到了进程里；`--append-system-prompt-file` 的背景生效。`mcp_status` 的答复是 `response.mcpServers[]`，每项 `{name, status, config, transport, scope, source}`，`source` 是 `user` / `project` / `dynamic`（`--mcp-config` 给的）/ `claudeai`；刚启动时是 `pending`，`system/init` 里的 `mcp_servers[]` 有 `connected` 这类状态。
- **Claude 的 `mcp_toggle {serverName, enabled}` 会写盘**：它把名字写进 `~/.claude.json` 里这个项目的 `disabledMcpServers`，以后的会话也停用。**所以 J43 不用它做按会话停用。** 按会话停用 Claude 自己的服务器改成：加 `--strict-mcp-config`，再把没停用的那几个连同 ycode 的一起写进 ycode 的 `--mcp-config` 文件。要永久停用才用 `mcp_toggle`，并且在界面上写明“以后的会话也停用”。
- **Codex**：`thread/start` 的 `config.mcp_servers.<名字>` 只对这个线程启动（`mcpServer/startupStatus/updated` 带 `threadId`），`config.toml` 前后不变；同一处写 `<名字>.enabled = false` 停用它自己配的，这个线程里就不启动。`developerInstructions` 的背景生效。调用工具前 Codex 发 `mcpServer/elicitation/request`（`_meta.codex_approval_kind = "mcp_tool_call"`），ycode 已经按审批处理。
- `mcpServerStatus/list` 只列全局配的服务器，不列按线程给的；按线程的状态要从 `startupStatus/updated` 收集。
