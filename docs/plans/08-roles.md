# 第 8 批：角色、调度、技能和 MCP 管理

[计划总览](README.md) · 设计：[角色](../design/roles/roles.md)、[调度和派出的会话](../design/roles/dispatch.md)、[技能](../design/roles/skills.md)、[MCP](../design/roles/mcp.md)、[CLI 接口核对](../design/roles/basis.md)

**状态**：大部分做完（2026-12-01、12-02），没做的写在下面各步的括号里，实现说明在 [`docs/roles.md`](../roles.md)。第 7 步（bot 和角色合一）12-23 被[第 21 批](21-bot-assistant.md)取代。

**已定（用户，11-30）**：

- 消息里的 `@角色` 是让主 agent 调度：主 agent 写任务、派出去、拿回报告、验收。
- 接力就是现有的同会话换 agent，不另做；角色只是进入切换菜单。
- 每个角色两个开关：可以被派活、可以派活给别人。“自动”指这一轮你没有点名；你点名的总是可以派。
- 派出去的会话没有输入框，由主 agent 驱动；人只能批准、停止、接管。第一版不允许人直接对子会话插话。
- 技能的总目录是 `~/.agents/skills`。
- bot = 角色 + 自己的文件夹、记忆、触发、渠道；人设走系统提示。**12-02 改**：只有 bot 一种东西，被调用时是纯角色、不带记忆，在自己的家里才有记忆和触发，家按需建（第 7 步）。
- 单独一批。

## 目标

建好的角色（背景、擅长、agent、模型、强度、权限上限、技能、MCP），在草稿里选它就由它开会话，在消息里点名它就由主 agent 派给它。派出去的会话像原生子 agent 一样显示在主会话的侧栏里，能看、能批准、能停止。一个技能装一次，所有 agent 都能用；MCP 在一个地方配好，按会话、按角色交给 agent，不改 CLI 自己的配置。

## 范围和顺序

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 前置 | 设计 |
|---|---|---|---|
| 1 角色本体（大部分已做 12-01，剩下的见 docs/roles.md） | 数据（`roles.json`，以及 `fuzz_roles`）、`RK_ROLES` 和 `CMD_ROLE`、设置的“角色”页和 Agent 页的“擅长”、背景注入三个驱动、续接身份带上角色（schema 加 `role`）、草稿的“执行者”选择块和切换菜单、多角色时回复上标出是谁 | G7（已做） | [角色](../design/roles/roles.md) J1–J6、J8 |
| 2 派出去的会话（core 和基本界面已做 12-01；卡片和侧栏面板没做，见 docs/roles.md） | `driven` 列和 core 的拦截、`send_to_thread` 和 `stop_thread`、来回的上限、“等你”冒泡、接管、侧栏面板和主会话里的卡片、会话列表里的计数 | G40–G46（已做） | [调度](../design/roles/dispatch.md) J15–J19、J21 |
| 3 调度（大部分已做 12-01：点名、名册、`list_roles`、`role` 参数和两个开关；J11、J12 没做，见 docs/roles.md） | `start_thread` 加 `role`、按令牌生成的名册和 `list_roles`、两个开关、`@` 列表里的角色组和 `CMD_PROMPT` 的点名字段、附给主 agent 的说明、点名的这一轮免批准、兜底（派不了、没照做） | 第 1、2 步 | [调度](../design/roles/dispatch.md) J10–J14、J20 |
| — | 第 3 步做完，“角色加调度”就完整了，可以停在这里用一段时间 | | |
| 4 技能（已做 12-01：看、装和删、按会话停用、按角色限定和角色自己的技能（Claude、Codex）；ACP 的角色技能也做了；agent 自己报的技能、监视文件夹、git pull 更新没做） | 技能 × agent 的表（`RK_SKILLS`，以及 `fuzz_skillmd`）→ 从 git 地址或文件夹装、信任确认、链接 → 按会话停用 → 按角色限定、只给某个角色用的技能；自测用假的 `HOME` | 第 1 步（只有按角色限定要用到） | [技能](../design/roles/skills.md) |
| 5 MCP（已做 12-01：来源和重复检测、库、Claude / Codex / ACP 的注入、状态、按角色限定、导入，都用真实 CLI 核过；没做：按会话停用 CLI 自己的服务器（设计没定界面；Claude 只能走 `--strict-mcp-config` 加重给）、OAuth、“测试连接”） | 三种来源和重复检测 → ycode 的库和按会话注入（这里一起做 F6）→ 状态 → 停用 → 按角色限定 → 导入（`fuzz_mcpimport`）→ OAuth | 第 1 步（只有按角色限定要用到） | [MCP](../design/roles/mcp.md) |
| 6 bot 引用角色（12-23 被第 21 批取代；已做 12-01：新 bot 建自己的角色，人设是背景；旧 bot 照旧用 SOUL.md） | `bots` 表的 agent、model、mode 换成 `role_id`；不再有单独的 `SOUL.md`，人设就是角色的背景 | 第 1 步；第 6 批的 bot 做到哪一步，就改到哪一步 | [角色](../design/roles/roles.md) J7（11-30 版） |
| 7 bot 和角色合一（12-23 被第 21 批取代，两者又分开；12-02 定，大部分已做 12-02，见 docs/roles.md；没做：自动化对话框里的暂停开关搬进 bot 对话框） | 界面上只有 bot：“角色”页改名“Bot”，一个对话框编辑全部；`sessions` 开关；家按需建、“打开它的家”、“拆掉家”；`bots` 表变成家的记录（`role_id` 唯一，删 `agent`、`model`、`mode`）；迁移（去掉 “ (bot)” 后缀、旧 bot 的 `SOUL.md` 读成背景）；去掉 `SOUL.md` 的旁路和自动化对话框的“它是谁…”；隐含角色“复制成 bot” | 第 6 步 | [角色](../design/roles/roles.md) J7 |

第 4、5 步和第 1–3 步之间没有硬依赖，可以先做。没有估工作量。

### 之后：派活链（12-04 设计；12-05 起单独成[第 12 批](12-chain.md)）

设计在 [派活链](../design/roles/chain.md)（J50–J60）。**12-05 起以 [12-chain.md](12-chain.md) 的步骤和闸门为准**，下面是 12-04 的原始顺序，留作记录：

| 顺序 | 内容 | 依赖 |
|---|---|---|
| 1 | J50 中断记下来、“继续”、重启后的队列；J56 链状态落盘 | 无；先验证三种 CLI 续接“工具调用到一半”的会话时的行为 |
| 2 | J51 自动模式、J52 没人答时到时拒绝 | 1（重启时没答的审批归 J50） |
| 3 | J53 人对被调度的会话说话、“还给它” | 无 |
| 4 | J54 子会话的模型、强度、用量（`threads.spent`、`yc_ev_spent`） | 无 |
| 5 | J55 跨项目派活（`bots.projects`、`start_thread` 的 `project`、`list_projects`） | 2 最好先有（管家多半无人值守） |
| 6 | J57 中途回话、J58 报告补 git 和唤醒节流 | 1 |

每步的自测见设计末尾（RESTARTCHAIN、AUTOMODE、DRIVENTALK、CHAININFO、CROSSPROJECT）。

## 开工时先验证的

- **第 1 步**：Claude 2.1.319 的 `--append-system-prompt-file` 能不能用（它只出现在 `--bare` 的说明里），以及和 `--resume` 一起用时的行为；Codex 0.172 续接时 `developerInstructions` 会不会换成新的。
- **第 2 步**：Claude 的 `can_use_tool`、Codex 的 elicitation 里，能不能认出 `start_thread` 的参数（免批准要用到）。
- **第 4 步**：Codex 是不是直接读 `~/.agents/skills`（用 `skills/list` 看 scope 和路径）；Claude 的 `--settings` 里 `skillOverrides` 这个键；`--plugin-dir` 挂上的技能叫什么名字；Codex `skills/extraRoots/set` 的生效范围。
- **第 5 步**：Codex 按线程的 `config` 里写 `mcp_servers` 能不能生效、会不会写回 `config.toml`；Claude 控制请求 `mcp_status`、`mcp_toggle` 的形状，以及停用是不是只对这次会话有效。

## 完成的标准

- 每一步都有自测场景，并在 `tests/run.sh` 里登记：
  - 第 1 步：ROLES，mock agent 看得到背景；
  - 第 2 步：DRIVEN，子会话的输入被拒、接管、“等你”冒泡；
  - 第 3 步：DISPATCH，点名后 mock-claude 派给 mock-codex，报告回来；
  - 第 4 步：SKILLS，在假的 home 里装和链接；
  - 第 5 步：MCPLIB，注入后 mock 看得到。
- 新的解析代码都有 fuzz target：`fuzz_roles`、`fuzz_skillmd`、`fuzz_mcpimport`。
- 用真实的 agent 各跑一次：`YCODE_AGENT=claude-code` / `codex-cli`，验证背景、点名派活、MCP 注入。这会消耗额度，跑之前先问用户。
- 侧栏面板、角色页、技能页要在 1100×600、900×700 的窗口里，用几十个角色、几百个技能、8 个以上子会话截图看。
- 实现说明写进 `docs/`：新开 `docs/roles.md`，技能和 MCP 那部分写进 `docs/agents-mcp.md` 或新开一个文件，并更新 CLAUDE.md 的 docs 索引。
