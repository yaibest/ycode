# 工作树：数据模型和创建

[设计总览](../README.md) · 计划：[第 1 批](../../plans/01-correctness.md)（第 1 步）、[第 4 批](../../plans/04-agent-worktree.md)（第 3 步）· 同组：[删除和恢复](delete-restore.md)、[拿回结果和界面](bring-back-ui.md)

对应问题清单的 C1、B2、F2、A11。对照 t3code、Orca、Cindy 的源码（只读调研，没有运行）。

## 现状的问题

| 方面 | 现在 | 问题 |
|---|---|---|
| 执行 | loop 上同步跑 `git worktree add`，最长 10 秒（`core.c:393`） | 期间所有会话和终端停住；大仓库被杀在半路 |
| 失败 | 弹一条提示，会话照样建在项目目录里（`core.c:394`） | 用户以为隔离了，其实没有 |
| 起点 | 固定是项目目录的 HEAD（`gitops.c:141`） | 不能选，不获取；未提交的改动不带过去 |
| 位置 | `<数据目录>/worktrees/<仓库名>/thread-<id>` | macOS 上路径里有空格，藏在 Finder 不显示的地方 |
| 创建之后 | 什么都不做 | `.env` 这类被忽略的文件不在；没有 setup |
| 登记 | `threads.worktree` 一列路径 | 没有“谁建的、从哪里开的、什么状态” |
| 删除 | 没有 | 磁盘和分支一直涨 |

已有而且合适的基础：标签、终端、文件视图都按 root 走，一个工作树就是一个 root；checkpoint 的快照机制可以直接拿来做“删除前的快照”和“带上未提交的改动”；运行配置的信任确认可以拿来管 setup 脚本。

## 七条设计结论

1. **创建异步、分阶段、能取消**；失败不悄悄改在项目目录里跑。
2. **归属靠登记，不靠路径**。ycode 建的才归 ycode 管，用户自己建的只显示、不清理。
3. **删除前先拍快照，分支默认保留**；删除只跟“删除会话”这个明确的动作走，绝不跟进程退出走。
4. **被忽略的文件能带过去**：`.worktreeinclude`（Claude Code、Cindy、Orca 都认）。
5. **起点可选、看得见**。
6. **带上未提交的改动**（三家都没有）：用开工作树那一刻的快照在新工作树里恢复，不动原目录。
7. **在本地把结果拿回来**（三家都没有）：“应用到项目目录”和“更新到最新的基线”。

## 数据模型

### 工作树表（core，schema 10）

```sql
worktrees(
  id INTEGER PRIMARY KEY,
  project_id INTEGER,   -- 属于哪个项目（它的仓库）
  path TEXT,            -- 绝对路径，唯一
  branch TEXT,          -- 现在的分支；外面改了分支时跟着更新
  base_ref TEXT,        -- 从哪里开的，给人看的："main"、"origin/main"
  base_oid TEXT,        -- 开的时候那个提交
  managed INTEGER,      -- 1：ycode 建的，归 ycode 清理；0：用户自己的，只显示
  state INTEGER,        -- 准备中 / 就绪 / 准备失败 / 文件夹不见了 / 删除中 / 已删除
  step INTEGER,         -- 准备或删除进行到哪一步（崩溃后接着做或回滚）
  keep INTEGER,         -- 1：不要自动清理
  trash_ref TEXT,       -- 删除前的快照 ref，到期后清掉
  created INTEGER, removed INTEGER)
```

- threads 加一列 `worktree_id`。迁移：每个不同的 `threads.worktree` 路径建一行（`managed = 1`，base 留空）；`threads.worktree` 继续写，给 UI 现有的字段用。
- 一个工作树可以有多个会话；一个会话同一时刻只在一个文件夹里。
- 只有 `managed = 1` 的行会被 ycode 删除。`git worktree list` 里有、表里没有的是用户自己的：照常列出，可以在上面开会话（这时建一行 `managed = 0`），永远不替用户删。
- 摘要随 `EV_THREAD` / `EV_SUMMARY` 发；完整列表是资源 `RK_WORKTREES`（按项目）。

### 位置和名字

| | 定为 | 为什么 |
|---|---|---|
| 根目录 | 项目里的 `.worktrees/`（12-03 用户改定，原来是 `~/ycode/worktrees/`），设置里可改成统一的根目录 | 一个项目的工作树放在一处，好清理，不散在家目录里。代价：放在仓库里面，靠 `.git/info/exclude` 挡住 git 和认它的工具；目录监视单独忽略；不认 `info/exclude` 的工具会看见它 |
| 仓库一层 | `<仓库名>-<仓库路径 hash 的 6 位>` | 两个同名的仓库不混 |
| 工作树目录 | `t<会话号>` | 短（Windows 路径长度）、唯一、**永不复用**（Claude Code 按工作目录存会话，复用会让新会话看到旧历史） |
| 分支 | `ycode/<第一条消息的英文词，最多 24 字符>-<会话号>`；没有可用的词就是 `ycode/t<会话号>`。前缀可在设置里改 | 工作树是发第一条消息时才建的，消息已经在手里，不需要事后用模型起名。仓库里已有叫 `ycode` 的分支时前缀换成 `ycode-` |

已有的工作树留在原位，不搬。

## 创建

```
确认 setup 的信任 → 登记：准备中 → 获取（可选） → 快照未提交的改动（可选）
→ worktree add → 复制被忽略的文件 → 恢复未提交的改动（可选）
→ setup 脚本（可选） → 就绪，消息交给 agent
```

### 怎么执行（第 1 步）

- 整个流程是 GIT 车道上的一个 KEEP 任务，按仓库串行。`CMD_NEW_THREAD` 立刻返回：会话马上出现，状态“准备工作树”，第一条消息已经记下、排在后面（和现在消息排在 checkpoint 任务后面是同一个机制）。
- **进度**：每进一步用 `yc_emit` 发一次状态；对话页里是一张准备卡片（步骤、正在做的那一步、取消）。
- **截止**：获取 60 秒；`worktree add` 10 分钟；复制 60 秒；setup 默认 10 分钟。用户随时可以取消（到“交给 agent”为止）。
- **回滚只有一条路**，失败、超时、取消、崩溃后启动时都走它：`git worktree remove --force <登记的路径>` → 目录还在且为空就删 → `git worktree prune` → 这次新建的分支如果还指着起点提交，用 `git update-ref -d refs/heads/<分支> <起点 oid>` 比较后删除。
- **失败之后**：会话留在“准备失败”，卡片上是 git 的原话和两个按钮：“重试”“改在项目目录里运行”。第二个要用户自己点。agent 经 MCP 开的会话失败时 `start_thread` 返回错误，不建会话。
- 命令：`git worktree add --no-track -b <分支> <路径> <起点 oid>`，带 `-c checkout.workers=0`。`--no-track`：不让一次没带参数的 push 推到起点分支；第一次推送用 `push -u origin <分支>`。
- 做完后删掉 `LOOP_RUN_SECONDS`（见 [`stability/loop-deadlines.md`](../stability/loop-deadlines.md)）。

### 起点（第 3 步）

| 选项 | 做什么 | 默认 |
|---|---|---|
| 当前的提交 | 项目目录（或发起会话所在工作树）的 HEAD | **默认**：本地优先的工具里最不意外，没推送的提交也在里面 |
| 某个分支 | 本地或远程的任意分支 | |
| 远程默认分支（先获取） | `git ls-remote --symref` 找默认分支，`git fetch --no-tags`；远程的提交不是本地同名分支的后代时用远程的，否则（本地领先）用本地的；获取失败或超时就用本地已有的 ref，并在卡片上写明“没能获取，用的是 N 天前的 origin/main” | 设置里可设成默认 |
| agent 开的（MCP） | 调用它的那个会话所在文件夹的 HEAD；不带未提交的改动 | 固定 |

### 带上未提交的改动（第 3 步）

项目目录有未提交的改动时，草稿的工作树选项下多一个勾选框“带过去”（默认不勾）。勾了：`worktree add` 之前对项目目录拍一次 checkpoint 式的快照（不动暂存区和工作区）；建好后在新工作树里 `yc_git_restore(新工作树, 快照)`。原目录一个字节都不动。被 git 忽略的文件不在快照里，走下一节。

### `.worktreeinclude`（第 3 步）

- 仓库根目录的文件，gitignore 语法。
- 候选只从“源目录里未跟踪且被忽略的文件”里取（`git ls-files --others --ignored --exclude-standard -z`），再用模式过滤。这样不会复制到仓库以外的东西。
- 上限：1000 个文件、256 MB、单个 64 MB；超了就停并在卡片上写明哪些没复制。符号链接照原样复制成链接。
- 复制用写时复制：macOS `clonefile`、Linux `FICLONE`，不行就普通复制。`os/` 里一个新能力 `copy`。
- 没有这个文件时：只复制 agent 的本地配置（未跟踪的 `.claude/settings.local.json`、`CLAUDE.local.md`、`.mcp.json`）。源目录有被忽略的 `.env*` 时，卡片上提示一次并给按钮“创建 .worktreeinclude”。**不擅自复制密钥文件。**
- 模式匹配进单元测试，解析进 `fuzz_wtinclude`（仓库里的文件不可信）。

### setup 脚本（第 6 步）

- 写在已有的 `.ycode/run.json` 里：`"worktree": { "setup": "pnpm install --frozen-lockfile", "wait": true }`。`setup` 可以是一条命令或某个运行配置的名字。
- 信任和运行配置完全一样（按哈希记住），**确认发生在动 git 之前**；不同意就不带 setup 继续创建。agent 经 MCP 开的会话只在已经同意过时才跑。
- 在新工作树这个 root 的一个终端标签里跑。环境变量：`YCODE_PROJECT_ROOT`、`YCODE_WORKTREE_PATH`、`YCODE_WORKTREE_BRANCH`、`YCODE_THREAD_ID`、`YCODE_WORKTREE_SLOT`（这个仓库里活着的工作树中最小的空闲序号，脚本可以用它推出不冲突的端口）。
- `wait` 默认 true：成功才把消息交给 agent。失败时工作树保留、不启动 agent，卡片上是“看终端 / 重试 / 不管它继续”。

### 子模块和大仓库

- 子模块第一版不初始化；仓库有 `.gitmodules` 时卡片上注明，需要的项目写进 setup。
- 大仓库先只用 `checkout.workers`。预热池和 APFS 克隆缓存等有了 `wtcreate` 基准的数字再决定。

## 别人交过的学费（落到设计里的）

| 教训 | 对应的设计 |
|---|---|
| 回收绑在“agent 进程结束”上，悄悄收掉还在用的工作树（Cindy） | 删除只跟用户的删除动作走 |
| 从过时的本地 HEAD 开，落后上千个提交 | 起点可选、看得见 |
| 获取被凭据弹窗卡住，创建挂死（Orca） | 获取有上限、关掉一切交互提示、失败用本地 ref |
| 过时的远程 ref 盖过本地没推送的提交（Cindy） | 只有远程是本地的后代时才用远程的 |
| 给 `worktree add` 设短超时，杀在半路留孤儿（t3） | 10 分钟，超时和取消走同一条回滚 |
| 信任检查放在 `worktree add` 之后，被拒绝的留孤儿（Orca） | 确认在动 git 之前 |
| 路径不能证明归属 | 登记表 |
| 列表失败当成“一个都没有”，清掉活着的登记（Orca） | A4：git 失败是错误，不是空 |
| 目录名复用 | `t<会话号>` 不复用 |
| 分段检出，agent 启动时文件还不在（Cindy） | 不做分段检出 |
| 继承的 `GIT_DIR` 一类变量让 git 全部失败 | `yc_run` 启动 git 前去掉（见 [`bring-back-ui.md`](bring-back-ui.md) 的健壮性清单） |
