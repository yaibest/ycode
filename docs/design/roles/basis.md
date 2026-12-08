# CLI 接口核对（第 8 批）

[设计总览](../README.md) · 同组：[角色](roles.md)、[调度](dispatch.md)、[技能](skills.md)、[MCP](mcp.md)

2026-11-30 核对本机安装的 CLI，角色、技能、MCP 的设计依赖下面这些接口。

**Claude Code 2.1.319**（`claude --help`，以及在程序里搜字符串）：

- 选项：`--append-system-prompt`、`--system-prompt`、`--agents`、`--agent`、`--plugin-dir`（只对这次会话有效，可以给多个）、`--plugin-url`、可以给多个的 `--mcp-config`、`--strict-mcp-config`、`--settings`、`--allowedTools`、`--disallowedTools`、`--add-dir`。
- `--append-system-prompt[-file]` 只出现在 `--bare` 的说明里，`-file` 形式**没有列成单独的选项**。
- 程序里有这些控制请求的名字：`mcp_status`、`mcp_set_servers`、`mcp_toggle`、`mcp_reconnect`、`mcp_message`、`reload_plugins`。**行为没有实测。**
- `--agents` 定义的子 agent 只在 Claude 自己内部用，不能跨 CLI。

**Codex 0.172**（`codex app-server generate-json-schema`）：

- `ThreadStartParams` 和 `ThreadResumeParams` 都有 `developerInstructions`、`baseInstructions`、`config`（任意对象）、`model`、`approvalPolicy`、`sandbox`。
- 方法：`skills/list`、`skills/config/write`、`skills/extraRoots/set`、`mcpServerStatus/list`、`mcpServer/oauth/login`、`config/read`、`config/batchWrite`、`config/value/write`、`config/mcpServer/reload`，还有 `plugin/*`。
- `Thread` 上有 `agentRole` 和 `agentNickname`（AgentControl 派出的子 agent），同样只在 Codex 内部。
- `codex features list`：`multi_agent_v2` 稳定、默认关；`agent_message_board` 在开发中。

**用户的机器**：`~/.agents/skills` 是总目录，`~/.claude/skills/*` 是指向它的链接，`~/.codex/skills` 另有自己的几个，没有 `~/.claude/agents`。

## 没核实的（开工时先验证）

见[第 8 批](../../plans/08-roles.md)“开工时先验证的”。
