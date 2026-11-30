# 依据：三家怎么做、本机核对过的（第 8 批）

[设计总览](../README.md) · 同组：[角色](roles.md)、[调度](dispatch.md)、[技能](skills.md)、[MCP](mcp.md)

2026-11-30 的只读调研：`sources/` 下三家的源码，由三个调研任务各读一家，**都没有运行**；另外核对了本机安装的 CLI。路径相对于各自的仓库根目录。

## 角色和人设

| | 最接近“角色”的东西 | 背景怎么交给 agent | 跨 CLI | 普通输入框里 @ 它 |
|---|---|---|---|---|
| **Orca** | Bot（`src/shared/bot-types.ts` 的 `BotSchema`）：`agent`、`launch{model, options{effort}}`、`permissionMode`、技能、成员。家目录 `~/.orca/bots/<folder>/` 里有 `SOUL.md`（身份）、`MEMORY.md`、生成的 `AGENTS.md`；有模板（`bot-templates.ts`） | Claude：`systemPrompt{preset:'claude_code', append}`；其他 agent 各用自己的机制（`bot-session-instructions.ts`） | 能 | 不直接执行，只在消息末尾附一行路由提示（`agentReferenceNote`）。bot 群聊房间里才真的由被 @ 的回复：`replyMode` 有 bot、all、mentions 三种（`bot-group-mentions.ts`） |
| **Cindy** | 伙伴：`bot_profiles`；`SOUL.md`、`memories/`、`system_prompt.md`；模型链 `ModelRoute` 最多 5 条，按顺序回退；技能、MCP、工具集各自是“继承 / 白名单”（`botProfileRuntime.ts`）。另有 Worker 角色（reviewer、developer、tester），只是标签加预填的任务，不注入提示 | 伙伴的提示词里有“你的队友”名册（`buildBotTeammateRoster`） | 能 | 不直接执行：@伙伴展开成 `[Referenced Cindy Bot]`，让当前 agent 用 `send_to_session` 联系它（`agentInputProjection.ts`）。群聊里没有 @ 人时，用一个辅助模型在 8 秒内判断要不要分工 |
| **t3code** | 没有。只有 `delegate_task` 的 `role` 枚举，效果是在任务前加一行“Act as the {role} sub-agent”（`delegatedTaskModes.ts`）。`ProviderInstance` 之上只有 `ModelSelection{instanceId, model, options}` | agent 的系统提示只能经实例的 `launchArgs` 传 | 委派能 | `@opus` 只插入一段文字 `model:<实例>/<模型>`（`composerModelMentions.ts`）；Shift 加点击可以选好几个模型，每个各开一个线程和工作树 |
| **CLI 自己** | Claude 的 `--agents`（2.1.319）；Codex 线程上的 `agentRole`（0.172 的 schema：“AgentControl 派出的子 agent 的角色”） | — | 不能，只在自己内部 | — |

## 跨 agent 调度

| | 工具 | 怎么选 agent | 结果怎么回来 |
|---|---|---|---|
| **Orca** | `orca orchestration worker-start --agent …`；SQLite 里的任务图和信箱 | 没有路由算法：用用户点名的，否则用自己所在的。普通 worker 没有能力描述；bot 有 `specialty`（`SOUL.md` 第一段，截到 120 字） | worker 调 `send --type worker_done`；协调者被唤醒。自动派活的 `Coordinator` 已经退役 |
| **Cindy** | Lead 22 个工具、Worker 8 个（`lizi-mcps/src/orca/server.ts`、`orca-bridge-mcp.ts`） | 由 Lead 模型自己决定；`list_available_models` 只给模型列表和档次，**没有“擅长什么”** | Worker 调 `send_to_lead`，或者一轮结束时自动转交，进 Lead 的队列并唤醒它 |
| **t3code** | `delegate_task`、`t3_thread_send/read/wait/interrupt` 等（`toolkits/orchestrator/tools.ts`） | 说明里写的规则：同一家用原生子 agent，跨家、要工作树、要指定设置时用 `delegate_task` | `delegatedCompletion` 唤醒父线程；子线程的权限不能比父线程宽 |

## 技能

| | 存储 | 交给各 CLI | 启停 |
|---|---|---|---|
| **Orca** | 先在 `.agents/skills/<名字>` 写一份规范副本，再给不读这个目录的 agent 建相对链接（Windows 上用 junction）；提供方注册表里 Codex、OpenCode、Gemini 都直接读规范目录（`skill-install-providers.ts`） | 链接 | 没有，只有装和删 |
| **Cindy** | 全局装到 `~/.agents/skills/`，再链接到 `~/.claude/skills`；安装记录另放在 `skillhub/manifests/` | Claude：每次会话在临时目录生成一个本地插件挂上（`managed-skill-plugins.ts`）；Codex：用隔离的 `CODEX_HOME` 加链接 | Claude 用 `--settings` 的 `skillOverrides`；Codex 用按线程配置的 `skills.config=[{path, enabled:false}]` |
| **t3code** | 不管理，只发现和调用 | Codex 发 `$name`；Claude 改写成 `/name` | 只读 Claude 的 `skillOverrides`，不写 |

## MCP

| | 数据 | 注入 | 用户自己配的 | 状态 |
|---|---|---|---|---|
| **Orca** | 按 bot 配：`bot-tools.json`，http 或 stdio | Claude：SDK 的 `mcpServers`；Codex：按线程的 `mcp_servers.*`；ACP：`session/new`。**都不写用户的配置** | 只读显示；Codex 的启停用 `config/batchWrite` | 会话里的 `/mcp` 面板：状态、工具数、登录、重连、开关 |
| **Cindy** | `custom_mcp_servers` 表，只支持 http 和 sse，密钥加密存 | Claude：SDK 的进程内服务；Codex：`-c mcp_servers.*`，密钥走环境变量；ACP：`mcpServers`，按对方声明的能力过滤 | 不导入，只做重复检测，由用户选用哪一边 | 用运行时的 `mcpServerStatus` |
| **t3code** | 不管理用户的 MCP | 只注入它自己的服务（Codex 按线程覆盖，不碰别的键） | 由 CLI 自己加载 | 失败时通知；Codex 的 OAuth 登录 |

## 本机核对（11-30）

**Claude Code 2.1.319**（`claude --help`，以及在程序里搜字符串）：

- 选项：`--append-system-prompt`、`--system-prompt`、`--agents`、`--agent`、`--plugin-dir`（只对这次会话有效，可以给多个）、`--plugin-url`、可以给多个的 `--mcp-config`、`--strict-mcp-config`、`--settings`、`--allowedTools`、`--disallowedTools`、`--add-dir`。
- `--append-system-prompt[-file]` 只出现在 `--bare` 的说明里，`-file` 形式**没有列成单独的选项**。
- 程序里有这些控制请求的名字：`mcp_status`、`mcp_set_servers`、`mcp_toggle`、`mcp_reconnect`、`mcp_message`、`reload_plugins`。**行为没有实测。**

**Codex 0.172**（`codex app-server generate-json-schema`）：

- `ThreadStartParams` 和 `ThreadResumeParams` 都有 `developerInstructions`、`baseInstructions`、`config`（任意对象）、`model`、`approvalPolicy`、`sandbox`。
- 方法：`skills/list`、`skills/config/write`、`skills/extraRoots/set`、`mcpServerStatus/list`、`mcpServer/oauth/login`、`config/read`、`config/batchWrite`、`config/value/write`、`config/mcpServer/reload`，还有 `plugin/*`。
- `Thread` 上有 `agentRole` 和 `agentNickname`（AgentControl 派出的子 agent）。
- `codex features list`：`multi_agent_v2` 稳定、默认关；`agent_message_board` 在开发中。

**用户的机器**：`~/.agents/skills` 是总目录，`~/.claude/skills/*` 是指向它的链接，`~/.codex/skills` 另有自己的几个，没有 `~/.claude/agents`。

## 没核实的（开工时先验证）

见[第 8 批](../../plans/08-roles.md)“开工时先验证的”。
