# 技能管理（J30–J35）

[设计总览](../README.md) · 计划：[第 9 批](../../plans/09-roles.md)（**设计已存，先不实现**）· 同组：[角色](roles.md)、[调度](dispatch.md)、[MCP](mcp.md)、[依据](basis.md)

## 现状

- ycode 只负责**把 agent 报上来的技能放进“/”菜单**：Codex 取 `skills/list`（带名字、说明、路径、scope、是否启用），Claude 取 `initialize` 的 `commands`。见 [docs/agents.md](../../agents.md)“/”命令。
- 不能装、不能停用，也看不到哪个 agent 有哪个技能。

## 已定：总目录是 `~/.agents/skills`（用户，11-30）

- **事实上的标准**：技能就是一个带 `SKILL.md` 的文件夹，总目录放在 `~/.agents/skills`，不读这个目录的 agent 用链接接过去。Orca 和 Cindy 都是这样做的（[依据](basis.md)）。
- **用户的机器已经是这样**（11-30 看过）：
  - `~/.claude/skills/*` 全部是指向 `~/.agents/skills/*` 的链接；
  - `~/.codex/skills` 里另有自己的几个，加上 `.system`。
- 谁直接读总目录：照 Orca 的注册表，Codex、OpenCode、Gemini 都读 `.agents/skills`；Claude 要靠链接（它读 `$CLAUDE_CONFIG_DIR/skills`，默认是 `~/.claude/skills`）。**Codex 这一条开工时用 `skills/list` 验证。**
- **每个档案的目录是分开的**：`CLAUDE_CONFIG_DIR`、`CODEX_HOME` 都按档案设置（[docs/agents-accounts.md](../../agents-accounts.md)），所以“链接到 Claude”要按档案各做一次。

## J30 看：技能 × agent 的表

- **来源**：
  - 正在跑的 agent 自己报的，优先用：Codex 的 `skills/list`，Claude 的 `commands`（来源写在说明末尾的括号里）。
  - 没在跑的 agent 就扫磁盘：总目录、每个档案的 Claude 和 Codex 目录、`~/.config/opencode/skills`，以及项目里的 `.agents/skills`、`.claude/skills`。
- 做成资源 `RK_SKILLS`（按 root），在 IO 车道上扫。只在技能页、角色对话框打开时订阅；有这些订阅时监视那几个目录。
- 解析 `SKILL.md` 的 frontmatter（`name`、`description`、`disable-model-invocation`、`user-invocable`），只读文件开头的 8 KB。**这是解析外部输入，要有 `fuzz_skillmd`。**
- 一次列出最多 `SKILLS_MAX`（512）个，多出来的标明“还有 N 个没列出”。
- 界面：设置里新的“技能”页。
  - 每个技能一行：名字、说明（截断，悬停看全文）、来源路径（`~` 缩写、中间省略）、哪些 agent 看得到（厂商标志）、链接状态。
  - 列表虚拟化，顶部的搜索框固定在滚动区外面。
  - 可以按 agent 过滤。

## J31 装和删

- **来源**：
  - git 地址：NET 车道上的 `git clone --depth 1`，120 秒，可以取消；
  - 本机文件夹。
  - zip 以后再做：没有解压库，Windows 上用系统自带的 tar 也要单独验证。
- **信任**：技能里可能带脚本，等于以后会被 agent 执行的代码。
  - 装之前给你看 `SKILL.md` 和文件列表，脚本单独标出来，确认后才装。
  - 更新（`git pull`）时给你看 diff，再确认一次。
  - 做法同运行配置的信任确认。
- **装到哪**：
  - 全局：`~/.agents/skills/<名字>`；
  - 项目：`<项目>/.agents/skills/<名字>`。这是写进仓库，确认时显示路径。
- **写盘**：先克隆或复制进同一目录下的 `.ycode-tmp-<名字>`，完成后再改名。启动时清掉残留的 `.ycode-tmp-*`。
- **链接**：给不读总目录的 agent 建链接。目前只有 Claude，按档案在 `<CLAUDE_CONFIG_DIR>/skills/<名字>` 建，Windows 上用 junction。
  - 那里已经有一个不是链接的同名文件夹：不覆盖，标成“冲突”。
  - 那里有一个指向别处的同名链接：问你要不要换掉。
- **记录**：ycode 装了什么、链接建在哪，记在 `<数据目录>/skills.json`（名字、来源、提交、建过的链接），不写进技能的文件夹（Cindy 也是这样分开记的）。
- **删除**：只删 ycode 装的技能和它建的链接。不是 ycode 装的，只给出“在访达中显示”。
- **这些都是在写你的 home 目录**，每一项操作都要确认并显示路径。

## J32 停用（按会话，不写 CLI 的配置）

ycode 自己记一份停用列表（`skills.json`），每次启动会话时交给 agent：

| agent | 怎么做 | 已核 |
|---|---|---|
| Claude | `--settings` 里给 `skillOverrides`，对停用的技能设成 `off`（Cindy 的做法） | 选项 `--settings` 在 2.1.319 有；`skillOverrides` 这个键**开工时验证** |
| Codex | `thread/start` 的 `config` 里给 `skills.config = [{path, enabled: false}]`（Cindy 的做法） | `config` 能放任意键（0.172）；`skills.config` 的形状开工时验证 |
| ACP | 做不到，设置页写明“这个 agent 不能按会话停用技能” | — |

不用 Codex 的 `skills/config/write`：它会写进用户的配置文件。

## J33 按角色限定

- 角色的 `skills`（[角色](roles.md) J1）是白名单：这个角色的会话里，不在名单上的技能照 J32 停用。
- **只给某个角色用的技能**：放在 `<数据目录>/roles/<id>/skills/`，不进总目录，按会话挂上去：

| agent | 怎么挂 | 已核 |
|---|---|---|
| Claude | 启动时生成一个本地插件，`--plugin-dir` 指向它。插件里是 `.claude-plugin/plugin.json` 加 `skills/` 下指向这些技能的链接（Cindy 的做法），命令名会变成 `插件名:技能名` | `--plugin-dir` 在 2.1.319 有，只对这次会话有效 |
| Codex | `skills/extraRoots/set`。Codex 每个会话一个 app-server（`drv_codex.c`），所以只影响这个会话 | 方法在 0.172 的 schema 里，生效范围开工时验证 |
| ACP | 在第一条消息里列出名字、说明和 `SKILL.md` 的路径，agent 用它自己的工具去读 | — |

## J34 测试不碰用户的东西

- CLI 是按 `HOME`（以及 `CLAUDE_CONFIG_DIR`、`CODEX_HOME`）找技能的。现在的自测只重定向了 `YCODE_DATA_DIR`，**这一批的自测必须连 `HOME` 也指到临时目录**：`tests/run.sh` 的 `fresh` 给一个假的 home。
- 单元测试里扫描和建链接的代码，全部对临时目录做。

## J35 不做 / 以后

| 不做的 | 为什么 |
|---|---|
| 市场、分享链接（Orca 的云分享、Cindy Hub） | ycode 不运营云服务（bot 的决定） |
| 从会话里提炼技能（Cindy 的 `/learn`） | 以后 |
| zip | 见 J31 |
| Claude 插件、Codex 插件（`plugin/*`）的管理 | 它们是技能、MCP、命令的打包，以后单独看。界面上叫“Claude Code 插件”“Codex 插件”，和 ycode 自己的插件系统分开叫 |
