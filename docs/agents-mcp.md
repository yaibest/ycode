# ycode 给 agent 的 MCP 服务

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## MCP 服务

- MCP 服务（`core/mcp/`）：core 在 127.0.0.1 的随机端口上开一个 Streamable HTTP 的 MCP 服务（只回 JSON，GET 回 405），每个 agent 启动时拿到自己线程的随机令牌（`uv_random`，令牌就是身份：只能看、只能开同一个项目的会话）：Claude 用 `--mcp-config` 指向数据目录 `mcp/` 下 0600 的文件（令牌不出现在进程列表里），另设 `MCP_TOOL_TIMEOUT`；Codex 用 `-c mcp_servers.ycode.url=…`、`bearer_token_env_var`（令牌在环境变量里）、`tool_timeout_sec`。四个工具：`list_threads`、`read_thread`（`handoff.c` 的文字）、`start_thread`（默认新工作树；这样开出来的会话不能再开，每个会话最多开 `MCP_STARTS` 个）、`wait_thread`（答复挂起到那个会话这一轮结束，`yc_mcp_turn_ended`，不让 agent 轮询；最长 1 小时）。agent 调用这些工具和别的工具一样要你批准：Claude 走 `can_use_tool`，Codex 走 `mcpServer/elicitation/request`（`drv_codex.c` 的 `on_elicitation`，答复是 `{action, content}`，表单按默认值填）。设置“允许 agent 使用其他会话”（`PREF_AGENT_TOOLS`，`agents.ycodeTools`，agent 下次启动时生效）。ACP agent 还没有接（`session/new` 的 `mcpServers`）。自测 `YCODE_SELFTEST_MCP`（mock_claude 真的发 HTTP 请求），真实 agent 用 `YCODE_SELFTEST_MCP_REAL=claude-code` / `codex-cli`（各花一轮，2026-11-27 两个都实测通过）。
