# 第 26 批：项目组、跑腿、项目介绍

[计划总览](README.md) · 设计：[项目组](../design/group/group.md)（PG1–PG7）、[派活](../design/group/work.md)（PW1–PW10）、[跑腿](../design/group/errand.md)（ER1–ER8）、[项目介绍](../design/group/intro.md)（IN1–IN7）

**状态**：2026-12-23 写成设计和计划，第 0 步（试验）做完，用户同意开工。第 1 步（跑腿）、第 2 步（项目介绍）、第 3 步（项目组的数据和界面）写完，12-23 合进 master。真实仓库上的对比做完：派活不划算，**第 4a、4b、5 步先不做**；第 3b、3c 步 12-24 做完，合进 master；3d（一起提交）12-24 做完，3e（一起跑）不做。2026-12-25：4a、4b、5 由[第 30 批](30-lead.md)取代，这一批只剩第 6 步收尾。

## 目标

- 在一个会话里说一件跨仓库的事，它自己挑项目、定接口、派活、查、跑起来，用户只看结果，点一次合并。
- 平时的每个会话也能把看代码、查资料派出去，不占自己的上下文。
- 一件小事不用读遍所有项目。

## 步骤和闸门

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 设计 | 前置 | 闸门（全部满足才开下一步） |
|---|---|---|---|---|
| 0 | 试验和核对（12-23 做完） | [group.md](../design/group/group.md) 的“试验” | 无 | 结果写回设计 |
| 1 | 跑腿（12-23 写完，见“第 1 步的经过”）：驱动按限制启动；`look_into`；子线程；显示；设置；用量 | ER1–ER8 | **第 25 批合进 master**（用它的 `owncall`、`ownrow`） | 自测 LOOK；真实 Claude 和 Codex 各看一次代码、查一次资料；上限每一条都有断言；工具行在小窗口看过截图 |
| 2 | 项目介绍（12-23 写完，见“第 2 步的经过”）：表和资源；写、核对、查过时；`list_projects`；项目菜单里的小窗；bot 的 `set_project_intro` | IN1–IN7 | 1 | 自测 INTRO；`fuzz_intro` 60 秒；用户的 10 个项目上写出来，请用户看对不对 |
| 3 | 项目组的数据和界面（12-23 写完，见“第 3 步的经过”）：`projects.kind`、成员表、文件夹、新建对话框、三种布局、会话的背景、改动条 | PG1–PG6 | 2 | 自测 GROUP；三种布局在 1200、1100×600、900×700 下、32 个成员，看过截图；旧客户端把它当普通项目，不出错 |
| 3b（做完） | 成员里也能回退：一轮的快照管几个文件夹，这一轮的改动按成员分，只退会话自己改过的文件、能撤销；附带的工作树用同一套（第 25 批留下的第 7 步） | [TF1–TF7](../design/group/turn-folders.md) | 3 | 真实的文件夹里量过快照耗时；单元测试；自测 GROUPBACK；没有附加文件夹的会话，发消息的耗时不变；真实 agent 改完退回去，`git status` 和开始时一样；全量 |
| 3c（做完） | 三个小缺口：`@` 成员的文件、终端开在成员里、记住在看哪个 | [group.md](../design/group/group.md) 的“接下来做的” | 3 | 自测 GROUP 加三条断言；`@` 在 32 个成员、几万个文件时，按键到出帧不超过 4 ms |
| 3d（做完） | 一起提交 | [PG8](../design/group/group.md) | 3b（分得出会话开始前就有的改动） | 自测 GROUPCOMMIT：三个成员，一个的钩子让提交失败，另外两个提交了，原来就有的改动没有混进去 |
| 3e（不做，12-24 用户定） | 一起跑 | 同上 | 3 | 自测 GROUPRUN：全部起来、全部停、关掉窗口不留进程；没确认过的命令先问 |
| 4a（由第 30 批取代） | 计划、约定、派出去、任务书；给每个成员分端口；setup 的同意挪进 core；`RK_PLAN` 和计划面板 | PW2–PW4 | 3 | 自测 PLAN、PLANFIRST、SETUPASK；`fuzz_plan` 60 秒 |
| 4b（由第 30 批取代） | 交活（查没提交的、留下的进程）、检查、挑错、退回、改约定、恢复 | PW5、PW6、PW9 | 4a | 自测 HANDIN、CONTRACT、REWORK、PLANCRASH；真实 agent 走通一件事，走到“通过”，自己去合并 |
| 5（由第 30 批取代） | 一起跑、结果卡片、一次合并、撤回 | PW7、PW8 | 4b | 自测 MERGE；真实 agent 走通两件事，其中一件中途改约定；合并到一半杀掉 core，不会合两次 |
| 6 | 收尾：手机（能看、能说、能批准）、文档、全量、fuzz、交叉检查 | — | 前面做了的 | 全量通过；`tools/fuzz.sh replay`、`tools/check-cross.sh` 过 |

```
第 25 批 ──► 1 ──► 2 ──► 3 ──┬──► 3b ──► 3d ──► 6
                             ├──► 3c ──────────► 6
                             └──► 3e ──────────► 6
（4a ──► 4b ──► 5：由第 30 批取代）
```

第 1、2 步和项目组无关也有用，可以先发版。第 3 步只有数据和界面，界面可以和第 2 步同时做，合进来时排在后面。

## 每一步动哪里

| 步 | 主要文件 |
|---|---|
| 1 | YAgent：`drv/driver.h` 的宿主钩子（这个会话的限制）、`drv/claude.c`、`drv/codex.c`；`core/agent/errand.c`（新：排队、上限、起、收、截止）；`core/agent/textjob.c`（挑 agent 和模型的三个函数，不改）；`core/mcp/errandtool.c`（新，做法同 `treetool.c`）；`core/mcp/mcp.c`（挂起的调用加一种）；用量；`client/owntool.c`、`ui/views/ownrow.c`；设置的 Agents 页 |
| 2 | `core/agent/introtext.c`（新，纯函数：收什么、读卡片、README 第一句）、`core/agent/intro.c`（新）、`core/store.c`、`proto/msg.h` 的 `RK_INTRO`、`CMD_INTRO`；`core/mcp/mcp.c` 的 `list_projects`；bot 的工具；`ui/views/introview.c`（新）；`tests/fuzz/fuzz_intro.c` |
| 3 | `core/group/`（新的子目录：`group.c`）、`core/store.c`、`proto/msg.h`、`proto/route.c`；`core/mcp/mcp.c` 的 `reaches()`；`ui/groups.c`、`ui/views/groupview.c`（新）；`threadlist.c`、Dock、项目按钮、三个视图的根 |
| 3b | `core/git/jobs.c`、`gitops.c`（只还原挑出来的文件）、新的 `core/git/turnfolders.c`（拍、比、挑，纯函数部分能单测）、`core/store.c`（schema 43）、`core/core.c` 的 `turn_checkpoint`、`revert_apply`；`RK_CHANGES` 按文件夹取；`ui/actions.c` 的回退对话框、`gitview.c`、`groupview.c`、会话里每一轮的“改动” |
| 3c | `ui/views/composer.c` 的 `@`、`term/termpanel.c`、`ui/session.c` |
| 3d | `ui/views/groupcommit.c`（新）；`core/git/jobs.c` 现有的提交 |
| 3e | `ui/views/groupview.c`、`core/term/` 现有的运行配置 |
| 4a | `core/group/plan.c`、`plantool.c`、`brief.c`（新）、`core/git/worktree.c`（同意从 core 读）、`core/store.c`（`command_consents`）；`ui/views/planview.c`（新） |
| 4b | `core/group/handin.c`、`checks.c`（新，RUN 车道）；ybase 的 `os/`：按工作目录找进程（新，三个系统各一份）；`core/agent/errand.c` 的挑错 |
| 5 | `core/group/runall.c`、`merge.c`（新，GITW 车道）；`core/term/termhost.c`；`ui/views/plandone.c`（新） |
| 6 | `src/client/views.c`、`apps/`；`docs/groups.md`（新）、`docs/agents-mcp.md`、`docs/core.md`、`docs/ui.md`、`docs/usage.md` |

新文件登记进 `core_internal.h`、`ui_internal.h` 的表和 `CMakeLists.txt`。计划的状态变化、步骤的先后、任务书的拼法写成纯函数，不起 core 就能测。

## 风险

| 风险 | 怎么办 |
|---|---|
| 主会话把事情卡住：计划没完成，也没有人在干活 | “等你”由 core 判断，不靠主会话说；每条拒绝都写明现在能做什么；PLAN 的自测里走一遍每种卡住的样子（停掉的步骤、没有新提交、写错的检查） |
| 返工停不下来 | 挑错分“会错”和“小事”，第二次只看退回的和新改的；一步最多退两次 |
| 约定写错，几个项目一起照着错 | 跑腿的给接口的完整样子；对不上时先核对代码；最后真的一起跑 |
| 花费比一个会话自己做多（小仓库上约 3 倍，真实仓库上同一单价约 2 倍） | 量过了，不划算：停在第 3 步。以后要做，也不当默认，并如实显示总花费 |
| 几个 agent 同时起服务，撞到用户本来在跑的服务，往里面写了数据（试验里碰到了） | 端口派活时就分好；任务书写明不碰不是自己起的服务；交活时查留下的进程（PW4、PW6）。这是规则加检查，不是锁：完全访问下拦不住，界面上如实写 |
| 跑腿改 YAgent 的驱动，弄坏平时的会话 | 限制只经一个钩子进来，没有限制时启动参数一个字不变（单元测试比对参数） |
| 合并动到用户的主分支 | 先全部预判再动手；带旧值更新；每个都能撤回；自测里杀掉 core |
| 和第 25 批改同样的文件（`mcp.c`、`worktree.c`、`ownrow.c`、`store.c`） | 分支接在它的最新提交后面；它先合，再合这一批 |

**先做哪个**：3b。它自己要一批的功夫（动发消息和回退这两条最要紧的路），单独开分支；3c 小，可以和它并着做。3d、3e 等 3b 合进去、用几天再定要不要。

## 第 1 步的经过

实现写在 [`agents-mcp.md`](../agents-mcp.md) 的“`look_into`”、[`subagents.md`](../subagents.md) 的“跑腿的”、[`agents.md`](../agents.md) 的“有限制的会话”。YAgent 升到 0.9.0（`ya_limits`），要先推。

| 闸门 | 结果 |
|---|---|
| 自测 LOOK、LOOKLATER、OWNTOOLS、OWNASK | 过；第 23 组其余的也过 |
| 真实 agent | Claude（haiku）9 秒、Codex（目录里最便宜的）10 秒，一个看代码、一个查资料，都答对；对比里 Claude 又派了 8 次 |
| 上限的断言 | 单元测试和自测里各有 |
| 截图 | 1100×600、900×700 看过 |
| 单元测试、分层、交叉语法检查 | 过 |
| 全量 `tests/run.sh`、Windows、Linux、手机应用 | 没有跑，全量留到第 3 步做完 |

## 第 2 步的经过

实现写在 [`agents-mcp.md`](../agents-mcp.md) 的“项目介绍”、[`core.md`](../core.md)、[`ui.md`](../ui.md)。和设计不同的地方在 [intro.md](../design/group/intro.md) 末尾；最大的一处是由一次一问一答写，不派跑腿的。

| 闸门 | 结果 |
|---|---|
| 自测 INTRO，和受影响的 LOOK、BOTOWN、MCP、TRANSLATE、OWNTOOLS | 过 |
| `fuzz_intro` | 两次各 51 秒（共约 100 万次），没有崩溃；`tools/fuzz.sh replay` 过 |
| 用户的十个项目 | 都写成了，6–18 秒一张；用户 12-23 看过，没问题 |
| 截图 | 900×700、1100×700 看过（中文） |
| 单元测试、分层、交叉语法检查 | 过 |
| 全量 `tests/run.sh`、Windows、Linux、手机应用 | 没有跑，全量留到第 3 步做完 |

## 第 3 步的经过

实现写在 [`core.md`](../core.md) 的“项目组”、[`ui.md`](../ui.md)、[`agents-mcp.md`](../agents-mcp.md)；做成什么样、没做什么在 [group.md](../design/group/group.md)。和原来的设计最大的不同：会话自己在成员里改，不派活；成员条写的是没提交的改动，不是谁在做什么。

| 闸门 | 结果 |
|---|---|
| 自测 GROUP | 过：900×700、1100×600、1200×800、1400×1000，三种布局 |
| 截图 | 看过。发现并改掉：900×700 的 Git 视图把状态栏挤出窗口（以前就会，项目组多一格才露出来） |
| 成员多 | 看过 15 个，没有到 32 个；上限的拒绝没有自测 |
| 真实 agent | Claude（haiku）一次，18 秒，一件没点名的事改对两个仓库，没碰第三个。Codex、pi、ACP 的没有试 |
| 旧客户端把它当普通项目 | 没有拿旧版本连过 |
| 单元测试、分层、交叉语法检查 | 过 |
| 合进 master 以后的全量 | 584 项全过 |
| 全量 `tests/run.sh`、`tools/fuzz.sh replay` | 过。全量第一次 565 过、21 失败：2 项是项目介绍的场景停在 bot 的会话上，后面的场景接着用了它（给它单独的数据目录）；19 项是 SSH 服务器的（第 35 组），当时机器负载到过 25。改完单独重跑这两组，151 项全过 |
| Windows、Linux、手机应用 | 没有跑 |

## 第 3b、3c 步的经过

实现写在 [`core.md`](../core.md) 的“一轮改了几个文件夹”、[`ui.md`](../ui.md)；和设计不同的地方在 [turn-folders.md](../design/group/turn-folders.md) 末尾。

| 闸门 | 结果 |
|---|---|
| 真实文件夹上快照要多久 | 18 个项目同时拍两个，共 1244 毫秒，在 3 秒以内 |
| 自测 GROUPBACK、GROUP（加了 `at_file`、`term`、`member`） | 过。GROUPBACK 在会话布局的窄窗口里手动跑时，附带工作树那一步没有打开 Git 视图，没看成 |
| 截图 | 1200×760、1100×700、900×700 看过。发现并改掉：退回去以后 Git 视图停在一直加载的骨架上；对话框先闪一下上次的数字 |
| `@` 在 32 个成员、6.4 万个文件时 | 每次按键 1.86 毫秒（不分片时 5.35） |
| 单元测试、分层、交叉语法检查 | 过（8596 项，新的 `turnback` 511 项） |
| fuzz | `fuzz_git`、`fuzz_client` 的 replay 过；60 秒的没有跑完（中途停了），其余目标的 replay 没有跑 |
| 全量 `tests/run.sh` | 582 过、3 失败：一项是手机应用的文案没有重新生成，已经生成；两项是“主机的构建下载”（第 36 组）超时，当时机器负载 33，单独重跑这一组全过。之后又改了回退时清理引用的几行，只重跑了 GROUP、GROUPBACK 和 `turnback` |
| 真实 agent | Claude（haiku）一次：29 秒改了两个仓库的三个文件，退回去以后三个仓库的 `git status` 都是干净的。Codex、pi 没有试 |
| Windows、Linux、手机应用 | 没有跑（手机的列表只有单元测试） |

## 第 3d 步的经过

做成什么样在 [group.md](../design/group/group.md) 的 PG8。原来写的是“会话开始前就有的改动默认不勾”，做的时候分细了一步：同一个文件里两边都改过的也不勾，单独写明。

| 闸门 | 结果 |
|---|---|
| 自测 GROUPCOMMIT | 过。连同提交、Git 视图、审阅、历史相关的八组，193 项全过 |
| 截图 | 1100×600、900×700 看过。发现并改掉：提示文字用了已经失效的内存，显示成乱码；提交信息的框没有边 |
| 单元测试 | 过（`turnback` 加了“谁改的”一节：之前、之间、之后有别人改动的，删掉的，提交过以后的，还没有提交的仓库，漏拍的一轮）；分层、Windows 和 Linux 的语法检查过 |
| fuzz | `fuzz_git` 45 秒、8 万次，没有崩溃 |
| 全量、真实 agent、Windows、Linux | 没有跑全量，只跑了受影响的几组；其余没有跑 |

## 和别的批

- **第 25 批**：做完，12-23 先合进了 master。要用它的调用和行的对应、会话类工具的行、右侧面板、拆开的创建工作树的流程。它用了 schema 40，这一批从 41 起。
- 第 20、22、23、24 批已经合进 master，没有依赖。
- 第 9 批（远程）仍在最后：项目组的成员先要求在同一个 core 里。

## 开工前还要核对

- ~~派活在真实的项目上划不划算~~：量过了，不划算，见 [group.md](../design/group/group.md) 的“真实仓库上的对比”。替身和验收脚本在 `research/bench/group-trial/`（只在本地）。
- ~~Codex 的 app-server 起跑腿的和 `codex exec` 是不是一样~~：核对过，真实的 Codex 看过一次代码（第 1 步）。
- 一轮进行当中自动压缩以后，Claude 和 Codex 的系统提示还在不在（第 3 步；手动压缩的 Claude 已经核对过，在）。
- 第 26 批开工时把设计里引到的函数名、行号对着新的 master 核一遍。
