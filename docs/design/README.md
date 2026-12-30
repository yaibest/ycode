# ycode 设计：稳固、性能、agent 核心、工作树、静态分析、bot、远程、角色

2026-11-30 · 基于 `master` `71a616c` · 计划见 [`../plans/README.md`](../plans/README.md)

这一组文档把 `research/` 里五份报告的结论整理成可以照着做的设计。它只回答“做成什么样、为什么”；“先做哪个、做到什么算完”在 plans 里。

## 来源

| 报告（`research/`） | 日期 | 这里用到的 |
|---|---|---|
| `ycode-项目评估.html` | 11-29 | 现状数字、缺陷、性能和工程方向 |
| `ycode-问题清单与方案.html` | 11-30 | A、B、C、U、K、T、D、S、L、F 共 101 条，轻量静态分析 |
| `ycode-agent核心调研.html` | 11-30 | G1–G62 共 41 条（编号不连续） |
| `ycode-bot方案.html` | 11-30 | bot 的数据、触发、渠道、安全 |
| `ycode-worktree方案.html` | 11-29 | 工作树的六步（问题清单的 B2、C1、F2、A11 指向它） |
| `ycode-远程设计.html` | 11-30 | 远程的三条路、认证、libnpf 之上的传输、平台（第四版；libnpf 的验证记录在它的 8.4） |

报告是当时的调研记录，不再更新。**两边不一致时以这里为准**；这里的条目做完后，实现说明写进 `docs/` 对应的文件（CLAUDE.md 的 docs 索引），并把条目从这里划掉。

## 现状（一句话）

macOS 上功能面已经很宽，已有基准的路径（启动、长对话、大文件、编辑、终端）全部达标或接近。短板是四处：

1. **有已确认的缺陷**：Git 视图不显示工作区改动、Linux 包里 git 跑错目录、停放区会丢未保存的改动、Codex 驱动里一处释放后使用、loop 上还有同步操作。
2. **异常路径和回收没做完**：checkpoint ref 和工作树只增不删；失败被显示成“没有数据”；agent 的续接失败、休眠、换 agent 都有会出错的洞。
3. **基准没覆盖大仓库**：文件树、@ 列表、快速打开、diff 标签、Markdown 预览每帧的工作量随总量增长，没有数字。
4. **测试会空过**：自测“等不到也继续”，第 1 条里的 Git 视图缺陷就是这样漏掉的。

## 已定的决定

| 决定 | 日期 | 影响 |
|---|---|---|
| 不做 LSP；改做文件内的轻量静态分析 | 11-29 | [`editor/lint.md`](editor/lint.md) |
| 工作树是会话所在的地方，不是侧栏的单位 | 11-29 | [`worktree/`](worktree/) |
| 做 bot；渠道先 Telegram，再飞书；飞书用 WebSocket 长连接 | 11-30 | [`bot/feishu.md`](bot/feishu.md) |
| bot 的渠道是“通用接口 + 适配器”，适配器不做 I/O，以后能做成插件 | 11-30 | [`bot/channel-interface.md`](bot/channel-interface.md) |
| WebSocket（TLS）客户端：macOS、Windows 用系统自带的；Linux 用 vendored 的 libwebsockets 加 Mbed TLS（做 Linux 时再引入）。远程模式要做时回头统一 | 11-30 | 同上，“传输”一节 |
| ycode 不运营云服务；外部事件靠“拉”或用户自己的中转（12-13 改：只运营远程平台的官方实例，以自建为主；bot 的外部事件仍不经平台） | 11-30 | [`bot/channels-security.md`](bot/channels-security.md)、[`remote/platform.md`](remote/platform.md) |
| core 常驻时支持登录时启动，并且要有托盘菜单 | 11-30 | [`product/tray-resident.md`](product/tray-resident.md) |
| 桌面应用是常态：点 app 即 core、托盘、窗口；托盘常驻并管理 core 和窗口；托盘与 core 同进程，窗口独立进程；本地单窗口；⌘Q = 完全退出，关窗口只关窗口；Linux 有托盘就上，没有则窗口退出即全退 | 12-04 | [`product/tray-resident.md`](product/tray-resident.md)；[第 11 批](../plans/11-desktop-resident.md) |
| 不支持 Intel Mac | 11-30 | [`product/platform.md`](product/platform.md) |
| app 体积预算 14 MB（12-23 定 12 MB，11-30 定 8 MB，原 6 MB；远程桌面、libnpf、opus、bot 的渠道、清单是之后加的） | 12-28 | [`performance/benchmarks-budgets.md`](performance/benchmarks-budgets.md) |
| `research/`、`docs/design/`、`docs/plans/` 进版本管理 | 11-30 | [`product/docs-structure.md`](product/docs-structure.md) |
| 实机先只跑 Windows（`ssh 102windev`）；Linux 实机推后 | 11-30 | [`product/platform.md`](product/platform.md) |
| `yc_theme_parse` 接上，做成自定义主题 | 11-30 | [`product/custom-themes.md`](product/custom-themes.md) |
| ~~外部触发的运行不放宽权限~~（12-23 改：主人的完全访问，别人的低一档） | 11-30 | [`bot/assistant.md`](bot/assistant.md) BT3 |
| 已有基准的路径不再继续压 | 11-29 | [`performance/benchmarks-budgets.md`](performance/benchmarks-budgets.md) |
| 远程的设计：SSH、直连、经平台中转；直连和中转用 libnpf；主机上 libnpf 放辅助进程；压缩用 zstd | 11-30 | [`remote/remote.md`](remote/remote.md)、[`remote/transport.md`](remote/transport.md) |
| 远程的平台服务端用 Go，单独的仓库，开源、可以自己部署；不指望 libnpf 作者的平台 | 11-30 | [`remote/platform.md`](remote/platform.md) |
| 服务器（SSH）：系统的 `ssh`，agent 经 ycode 的 MCP 工具操作，权限、审批和记录在 core；和“SSH 远程环境”是两回事 | 12-23 | [`remote/servers.md`](remote/servers.md) |
| 远程要做，放在最后（第 9 批；取消 11-30 的“先不实现”） | 12-01 | [`../plans/09-remote.md`](../plans/09-remote.md) |
| 角色、调度、技能和 MCP 管理单独一批（第 8 批，在第 7 批之后；12-01 取消“先不实现”） | 11-30、12-01 | [`roles/`](roles/)、[`../plans/08-roles.md`](../plans/08-roles.md) |
| 消息里 `@角色` 由主 agent 调度；派出去的会话没有输入框，人只能批准、停止、接管；每个角色两个开关 | 11-30 | [`roles/dispatch.md`](roles/dispatch.md) |
| 技能的总目录是 `~/.agents/skills`；bot = 角色 + 文件夹、记忆、触发、渠道，人设走系统提示 | 11-30 | [`roles/skills.md`](roles/skills.md)、[`roles/roles.md`](roles/roles.md) J7 |
| ~~只有 bot 一种东西（角色并进来）~~（12-23 取代，见下一行） | 12-02 | [`roles/roles.md`](roles/roles.md) J7 |
| 角色和 bot 重新拆开（取代上一行）；bot 默认完全访问，按“话是谁说的”分档；bot 自己建自动化；飞书、GitHub 暂停 | 12-23 | [`bot/assistant.md`](bot/assistant.md) |
| 飞书恢复；bot 自己写的技能和记忆同一条规则（主人的轮次直接生效，其余等确认）；先补 bot 的功能再发版 | 12-25 | [`bot/reach.md`](bot/reach.md)、[第 29 批](../plans/29-bot-reach.md) |
| bot 的记忆做成受保护的记录；“主人的话”按这一轮是谁发起的判断；外人写的规则进“等你确认” | 12-02 | [`bot/memory.md`](bot/memory.md) |
| bot 有自己的页面：一个主对话（可换新，旧的保留）加旁支对话；侧栏头像行，旁边面板分标签；~~@ bot 仍不带家~~（12-23 改：@ bot 在它自己的文件夹里开对话，带记忆） | 12-03 | [`bot/page.md`](bot/page.md) |
| 派活链：中断记下来，人自己的会话给“继续”、子会话交主会话决定、自动化按 bot 开关；bot 可开“自动模式”由 ycode 代为同意（默认关），没开又没人答的到时拒绝；人可以对被调度的会话说话；bot 可去登记的项目派活（以后的管家）；子会话的模型、强度、token 给人和主 agent 看（第 12 批，12-08 做完） | 12-04 | [`roles/chain.md`](roles/chain.md) |
| 派活链单独成第 12 批，每一步有闸门；加 J59（启动选项不丢）、J60（agent 之间的消息按卡片显示：Markdown、来源、模型、强度、用时、token）；无人值守的一次运行有总上限 | 12-05 | [`roles/chain.md`](roles/chain.md)、[`../plans/12-chain.md`](../plans/12-chain.md) |
| 资源层保留骨架，改策略：版本随内容、core 留结果先给旧的、车道按隔离分、每个 root 一份 git 快照（改掉异步资源设计第 7 节“core 只存 hash”和“每个键独立计算”） | 12-04 | [`performance/resource-layer.md`](performance/resource-layer.md) |
| 自定义高亮：主题按 token 细分配色；用户的语言文件（`yb_language` 的 JSON 形式，可继承内置语言），core 读、两边各自建表；不导入 TextMate / Sublime 语法 | 12-08 | [`editor/custom-syntax.md`](editor/custom-syntax.md)（12-08 已做） |
| 回复翻译：每段回复的复制后面加“翻译”，流式、只在界面显示、不进对话；core 以不落盘的方式起一次 Claude 或 Codex 协议的 CLI（空目录、工具全关），设置里选 agent、模型、思考层级、目标语言 | 12-09 | [`agent/translation.md`](agent/translation.md) |
| 发送前翻译：你发的消息先自动译成设置的语言（默认英文）再发给 agent，条目里留着原文和译文可以对照；翻译中、失败（重试或发原文）都有状态；全局开关 | 12-10 | [`agent/translation-send.md`](agent/translation-send.md) |
| 划词翻译：对话、编辑器、终端里选中文字，就地弹出流式译文，不进对话、不落库，内存里 LRU 缓存；文本任务的通道改成 CLI 3 个、直连 6 个分开算（做完） | 12-13 | [`agent/translation-select.md`](agent/translation-select.md) |
| 人自己的会话也能开“ycode 代为同意”：每个会话自己的开关，放在模式块菜单里单独的一节（不画成 agent 的模式），默认关、不记住；只答“允许一次”；子会话继承。agy 先用它自己的 `auto` 模式 | 12-11 | [`agent/auto-approve.md`](agent/auto-approve.md) |
| ACP 的 `_meta` 不为某一家写分支：驱动只认语义，各家的路径收进一张映射表；标准化后改读标准字段。agy 不另写驱动，继续走 ACP | 12-11 | [`agent/acp-meta.md`](agent/acp-meta.md) |
| pi（`pi --mode rpc`）做原生驱动（12-11 定要做）；pi 没有审批，只做扩展对话框的显示和回答，不自带 TS 扩展 | 12-11 | [`agent/pi.md`](agent/pi.md) |
| 项目 Dock：侧边 rail 和底部放大式 Dock，按会话状态做动画；rail 和底部不同时出现；A 里可选（默认关），工作台里必需，C 不支持；点图块进最早等你的会话，悬停列出等你和出错的会话；项目图标可从仓库固定路径自动找；快捷键 ⌘⌥1–9、⌘⌥0、⌘⌥↓ / Alt+ 同 | 12-09 | [`product/project-dock.md`](product/project-dock.md) |
| Markdown 所见即所得：让“预览”可以编辑，光标和选区记在原文上，只露出光标碰到的元素的标记；不改代码编辑器，不做富文本模型；写作规则翻译自 Winc `ad6d8bf`（设计写成，待用户定三条） | 12-23 | [`editor/markdown-live.md`](editor/markdown-live.md) |
| 测什么、怎么盯 CI 由 agent 定：它起后台任务，程序守着，结束了叫醒它；程序不照写死的命令检查（第 30 批 R5） | 12-29 | [`agent/tasks.md`](agent/tasks.md) |
| YCode 自己的 MCP 工具在对话里写出动了哪个对象，点行就去：会话类在右侧面板打开；关系由 core 在执行时记进条目，按 CLI 给的调用编号对应，不从文字里猜；条目只存编号（第 25 批，做完） | 12-23 | [`agent/own-tools.md`](agent/own-tools.md) |
| agent 建的工作树也归到会话：加 `create_worktree` 工具，别的办法建的从 `git worktree list` 发现；会话的主文件夹不变，工作树附带在上面；谁建的和谁清理分开记（第 25 批，做完；四条取舍按建议做） | 12-23 | [`worktree/agent-made.md`](worktree/agent-made.md) |
| 项目组：一个产品由几个项目组成，是带成员名单的特殊项目，和空间是两样东西；主会话挑项目、定接口约定、直接派活，用户只看最终结果；看代码和查资料派“跑腿”的去做；每个项目记一份介绍；会话默认完全访问，介绍存在 ycode 里（设计写成；试验和真实仓库上的对比做完：派活不当默认；跑腿、项目介绍、项目组的数据和界面写完） | 12-23 | [`group/group.md`](group/group.md) |
| 派活由项目的主会话排，不为了同时跑很多：一个项目一份清单，一件事一个会话，由程序往下推；手动、自动、全自动三档；做完先合到清单自己的分支，合到本地主分支是开关，推送一直先问；bot 只看和转达；排在最后做（取代项目组里的派活设计） | 12-25 | [`lead/lead.md`](lead/lead.md)、[第 30 批](../plans/30-lead.md) |
| 自研 agent：YAgent 里自己做一个 agent（三大协议、循环、会话文件、审批、内置工具），扩展只走进程外（MCP、钩子命令、技能）；接进 ycode 当第五个 agent 是最后一步，那之前会话仍只由 CLI 驱动；钩子没答清楚当拒绝；第一版没有沙箱，默认先问 | 12-28 | [`yagent/library.md`](yagent/library.md)、[第 31 批](../plans/31-yagent.md) |
| 布局拆成三层：组件、容器（分栏、区块栈、标签宿主、浮层）、预设（几何树静态数据 + 行为策略）；树不开放给用户；先重构再加布局，重构前后 A、C 截图逐像素一致 | 12-09 | [`product/layout-composition.md`](product/layout-composition.md) |
| 第三种布局“工作台”：左栏 Bots + 当前项目的会话 + 文件/搜索/Git，主区对话 + 右侧编辑区（自动开合），Dock 必需；会话列表不加“所有项目”开关；C 保留且仍是默认 | 12-09 | [`product/layout-bench.md`](product/layout-bench.md) |
| 空间（给项目分组）：一个项目最多在一个空间，数据归 core；Dock 是按空间分行的项目面板，设置里能关成一条（12-24 改）；拖进空间、拖进框里新建；会话布局切换空间，底部“动态”列所有空间 | 12-23 | [`product/spaces.md`](product/spaces.md) |
| 用量统计扫本机所有 CLI 的日志（增量索引、按小时汇总）；额度由 CLI 自己报或用档案的 key 查，不读任何 CLI 的登录凭据；Gemini CLI 不做，以 agy 为准 | 12-08 | [`product/usage.md`](product/usage.md) |
| os 网络层单独设计：只有 core 上网；HTTP 和 WebSocket 一个接口，macOS NSURLSession、Windows WinHTTP、Linux curl 子进程；流式、背压、等网络不占线程；现有七处 curl 迁过去；局域网 http 按档案开关放行、环境变量代理优先、代理只用系统身份认证、macOS 的 WebSocket 改 NSURLSession（HTTP 和 macOS、Windows 的 WebSocket 12-11 已做，`docs/network.md`） | 12-11 | [`os/network.md`](os/network.md) |
| 模型 API 客户端：文本任务（翻译、提交信息）可以直连档案的 OpenAI Chat Completions / Anthropic Messages 端点，不起 CLI；会话仍只由 CLI 驱动；不借用 CLI 的订阅登录；仅直连的端点不是 agent；用量记进统计（12-12 定并做完） | 12-11 | [`agent/api-client.md`](agent/api-client.md) |
| os 文件系统层（12-13 做完，分支 `ycode/fs-layer`）：写类操作和“外面来的路径”只有一种写法；碰磁盘的进 `os/fs`，返回错误码并能说出原因；原子写建时即 0600、fsync；Windows 的目录联接、只读文件、被占用重试、长路径、保留名写在一处；`check-deps.sh` 禁止直接调写类函数 | 12-12 | [`os/fs.md`](os/fs.md) |
| 手机端：只做客户端；iOS（Swift、SwiftUI）和 Android（Kotlin、Compose）两个原生应用，不用 CUI，放在本仓库的 `apps/`；连接和协议放进新的 C 层 `src/client/`，桌面也用它；最低 iOS 17、Android 8；手机默认 FULL 档；核心是会话和项目，文件、终端、编辑排后；优先用成熟的库（取消此前的“移动端不做”） | 12-17 | [`mobile/mobile.md`](mobile/mobile.md)；[第 17 批](../plans/17-mobile.md) |
| 共享库：底层、界面部件、agent 核心拆成三个独立仓库 ybase（无界面，不链 CUI）、YKit（cui-kit 改名、扩大）、YAgent；YKit 和 YAgent 互不依赖；前缀 `yb_`、`kit_`、`ya_`（ycode 自己的继续 `yc_`）；第三方 C 库以目录 vendored；库里不嵌套依赖的 submodule；12-21 做完 | 12-20 | [`libs/libs.md`](libs/libs.md)；[第 18 批](../plans/18-libs.md) |
| 菜单、弹窗、提示、卡片同一套表面；勾在行尾；弹窗五种尺寸；选项目一个部件；小操作用图标按钮 | 12-30 | [`ui/surfaces.md`](ui/surfaces.md) |
| 明确不做或推后 | 此前 | WebView、事件日志 / projection、预测下一条消息、统一的权限分级 |

## 怎么读条目

每条有编号、级别、量、依据。编号沿用报告的，不重排，方便对回去。

- **级**：P0 现在就错、会丢东西或挡着发布；P1 违反 CLAUDE.md 自己的约束、迟早出事；P2 值得做，先量再做或排后面；P3 顺手。
- **量**：小（一两个文件、半天内）、中（几个文件、要加自测）、大（要设计）。
- **依据**：实测（跑出来的）、已核（读过对应代码）、审计（来自只读审计，**动手前先看一眼代码**）。
- 文件名后的行号是 `aa29e31` 时的，只用来定位，以符号名为准。

2026-11-30 在 `71a616c` 上抽查过，仍然存在：A1（`ui/model.c` 三处 `M.diff_thread` 判断）、A2（`os/proc_posix.c` 的 `addchdir_np`）、G4（`drv/codex.c` 里放错位置的 `free(s->steer_text)`）、T2（`run.sh` 里没有 `YCODE_SELFTEST_REVERT`）。其余没有重新核对。

## 索引

| 领域 | 文件 | 条目 |
|---|---|---|
| 稳固 | [`stability/defects.md`](stability/defects.md) | A1–A11 正确性缺陷 |
| | [`stability/reclaim-limits.md`](stability/reclaim-limits.md) | B1–B12 回收和上限 |
| | [`stability/loop-deadlines.md`](stability/loop-deadlines.md) | C1–C8 loop、截止时间、退出 |
| | [`stability/testing.md`](stability/testing.md) | T1–T8 测试 |
| | [`stability/scan-1223.md`](stability/scan-1223.md) | SC1–SC26 12-23 全面扫描：会话和 agent、数据、界面、耗电和性能、工程（第 20 批） |
| 性能 | [`performance/benchmarks-budgets.md`](performance/benchmarks-budgets.md) | 今天的数字、要补的基准（T6）、预算（K10、K11） |
| | [`performance/ui-frame.md`](performance/ui-frame.md) | U1–U19 UI 每帧的工作量，S3、S4 |
| | [`performance/core-datapath.md`](performance/core-datapath.md) | K1–K9 core 的数据通路 |
| | [`performance/resource-layer.md`](performance/resource-layer.md) | V1–V12 资源层的第二版：版本、缓存、车道、git 快照、观测（第 10 批） |
| agent 核心 | [`agent/driver-turn.md`](agent/driver-turn.md) | G1–G15 驱动和轮次 |
| | [`agent/handoff.md`](agent/handoff.md) | G20–G29 换 agent 和交接、通用回退 |
| | [`agent/multi-agent.md`](agent/multi-agent.md) | G40–G52 多 agent，G60–G62 空闲回收 |
| | [`agent/accounts.md`](agent/accounts.md) | AC1–AC9 更多 CLI 的多账号：Claude 换账号的两处修复、隔离表、加账号前的确认、登录和状态、Grok、额度（第 28 批） |
| | [`agent/auto-approve.md`](agent/auto-approve.md) | AA1–AA9 会话的“代为同意”：模式菜单里的开关、存法、判断、子会话、agy 的 auto 和完全访问 |
| | [`agent/acp-meta.md`](agent/acp-meta.md) | AM1–AM8 ACP 的 `_meta`：语义开关加各家路径的映射表（升级原因、插话、追加系统提示、分叉） |
| | [`agent/pi.md`](agent/pi.md) | PI1–PI12 pi 的 RPC 驱动：命令和事件的对应、用量、会话文件、权限（扩展对话框）、项目信任 |
| | [`agent/tasks.md`](agent/tasks.md) | TK1–TK8 后台任务：agent 起、程序守着的命令（跑一次、隔一会儿看一次），结束了叫醒它（第 30 批 R5） |
| | [`agent/own-tools.md`](agent/own-tools.md) | OT1–OT12 YCode 自己的工具：条目里记什么、调用和行的对应、每个工具的行和去处、右侧面板、派活卡片、审批卡片、手机（第 25 批） |
| 工作树 | [`worktree/model-create.md`](worktree/model-create.md) | 数据模型、位置、创建 |
| | [`worktree/delete-restore.md`](worktree/delete-restore.md) | 删除、丢失、恢复、启动时收拾 |
| | [`worktree/bring-back-ui.md`](worktree/bring-back-ui.md) | 拿回结果、界面、健壮性、不做的 |
| | [`worktree/agent-made.md`](worktree/agent-made.md) | AW1–AW8 agent 建的工作树：`create_worktree`、数据模型、Claude 的进入和离开、发现、卡片、删除、上限（第 25 批） |
| 编辑器 | [`editor/analysis-thread.md`](editor/analysis-thread.md) | U12、S1 文档分析线程和 `editor.c` 拆分 |
| | [`editor/lint.md`](editor/lint.md) | F1 轻量静态分析 |
| | [`editor/custom-syntax.md`](editor/custom-syntax.md) | Y1–Y6 自定义高亮：按 token 配色、用户的语言文件、两边的语言集和换集合 |
| | [`editor/markdown-live.md`](editor/markdown-live.md) | ML1–ML9 Markdown 所见即所得：在哪能编辑、原文和画面的对照、显示哪些标记、键和输入法、写作规则、表格、性能、测试（第 24 批） |
| | [`editor/markdown-insert.md`](editor/markdown-insert.md) | MI1–MI4 Markdown 预览里的“/”插入、选区工具条、粘贴和图片的存放（第 24 批第 4 步） |
| bot | [`bot/bot.md`](bot/bot.md) | 身份、事件、一次运行 |
| | [`bot/assistant.md`](bot/assistant.md) | **bot 重做**（12-23，BT1–BT14）：角色和 bot 的分工、权限、自动化工具、问主人、概况；和同组旧文档不一致时以它为准 |
| | [`bot/reach.md`](bot/reach.md) | **bot 补全**（12-25，BR1–BR10，做完，飞书等用户扫一次码）：搜对话、技能、`watch` 和本机 webhook、文件、飞书扫码、住在服务器上、只读巡查 |
| | [`bot/channel-interface.md`](bot/channel-interface.md) | 渠道的通用接口、适配器、宿主、传输（含 WebSocket 客户端的选型）、插件化 |
| | [`bot/memory.md`](bot/memory.md) | 记忆：受保护的记录、历史和撤销、等你确认、整理 |
| | [`bot/page.md`](bot/page.md) | bot 页：主对话、旁支对话、动态、记忆、自动化、设置；侧栏的 bot 行 |
| | [`bot/feishu.md`](bot/feishu.md) | 飞书长连接 |
| | [`bot/channels-security.md`](bot/channels-security.md) | 渠道一览、安全、界面、待定的 |
| 产品 | [`product/feature-gaps.md`](product/feature-gaps.md) | F3–F14 其余功能缺口 |
| | [`product/tray-resident.md`](product/tray-resident.md) | core 常驻、登录时启动、托盘菜单 |
| | [`product/custom-themes.md`](product/custom-themes.md) | S6 自定义主题 |
| | [`product/platform.md`](product/platform.md) | L1–L7 平台 |
| | [`product/spaces.md`](product/spaces.md) | SP1–SP8 空间：数据和协议、Dock 的模式、图标网格、拖拽、创建和管理、会话布局、跳转（第 23 批） |
| | [`product/usage.md`](product/usage.md) | Q1–Q14 用量统计（日志索引、口径、查询）和套餐额度（CLI 报的、API 和中转、刷新和出错、界面）（第 13 批） |
| 界面 | [`ui/surfaces.md`](ui/surfaces.md) | 浮着的东西同一套表面、勾的位置、弹窗的五种尺寸、长表单、选项目、图标按钮、卡片 |
| | [`product/docs-structure.md`](product/docs-structure.md) | D1–D5 文档，S2、S5、S6 结构 |
| 远程 | [`remote/remote.md`](remote/remote.md) | 场景、结构、身份和认证、主机的辅助进程、SSH、客户端、远程时行为不同的、威胁模型（第 9 批） |
| | [`remote/transport.md`](remote/transport.md) | libnpf 之上：通道、跨通道的顺序、远程终端、紧凑编码、压缩、慢客户端、会话层、上限、指标 |
| | [`remote/platform.md`](remote/platform.md) | Go 平台：范围、和 ycode 的约定、计费策略、隐私、自部署、两个仓库一起测 |
| | [`remote/servers.md`](remote/servers.md) | SV1–SV15 经 SSH 操作服务器：登记和导入、连接、认证问答、sudo、权限和只读命令、给 agent 的工具、操作记录、管理页、终端和 SFTP（第 22 批） |
| 共享库（第 18 批） | [`libs/libs.md`](libs/libs.md) | LB0–LB8 ybase、YKit、YAgent 的划分、要先断开的耦合（D1–D6）、改前缀、submodule 的规矩、每个库要带的 |
| 角色（第 8 批） | [`roles/roles.md`](roles/roles.md) | J1–J9 角色的数据、背景注入、续接身份、三个入口、设置页、和 bot 的关系 |
| | [`roles/dispatch.md`](roles/dispatch.md) | J10–J21 点名、名册和两个开关、`start_thread` 的改动、派出去的会话（没有输入框、两个新工具、来回的上限、接管）、侧栏面板 |
| | [`roles/skills.md`](roles/skills.md) | J30–J35 技能 × agent 的表、装和链接、按会话停用、按角色限定、测试用假的 home |
| | [`roles/mcp.md`](roles/mcp.md) | J40–J47 三种来源、按会话注入（含 F6）、状态、停用、按角色限定、OAuth、导入 |
| | [`roles/chain.md`](roles/chain.md) | J50–J60 派活链：中断与“继续”、自动模式和一次运行的总上限、没人答时到时拒绝、人对子会话说话和“还给它”、子会话的模型和用量、跨项目派活、链状态落盘、中途回话、报告补 git、启动选项不丢（J59）、agent 之间消息的卡片（J60）（第 12 批） |
| | [`roles/basis.md`](roles/basis.md) | CLI 接口核对：角色、技能、MCP 用到的 Claude 和 Codex 接口（11-30 本机核对） |
| 项目组 | [`group/group.md`](group/group.md) | PG1–PG7 项目组：和空间、bot 的分别，数据和协议，会话拿到的说明和上下文，三种布局里的样子，没有做的，落地顺序，试验的结果（第 26 批） |
| | [`group/work.md`](group/work.md) | PW1–PW10 派活（12-25 由 [`lead/`](lead/) 取代，留着看理由）：全程、谁决定什么、计划和接口约定、任务书、交活和检查、返工、一起跑、一次合并、出错和恢复 |
| | [`group/errand.md`](group/errand.md) | ER1–ER8 跑腿：看代码、查资料、挑错派一次性的只读子 agent，只收结论；所有会话都能用 |
| | [`group/intro.md`](group/intro.md) | IN1–IN7 项目介绍：记什么、存哪里、怎么写、怎么查过时、给谁、小事怎么走；含试验的数字 |
| | [`group/turn-folders.md`](group/turn-folders.md) | TF1–TF7 一轮改了几个文件夹：成员和附带的工作树也拍快照，这一轮的改动按文件夹分，只退会话自己改过的文件（12-24 做完） |
| 主会话和清单 | [`lead/lead.md`](lead/lead.md) | LD1–LD10 主会话和清单：三样东西、三档、合并开关、谁能决定什么、主会话、和 bot 的分工、界面、和原来的派活设计对照、真的 agent 试过的（第 30 批，在做） |
| | [`lead/worklist.md`](lead/worklist.md) | WL1–WL12 清单怎么走：一件事记什么、是不是你说的、在等谁、工具、推进的规则、开工和任务书、交活和检查、退回、问和答、上限、恢复、几个数 |
| | [`lead/merge.md`](lead/merge.md) | MG1–MG7 合并和撤回：清单分支、到主分支、撤回、子模块、一件事动几个仓库、清理；命令都试过 |
| | [`lead/outcomes.md`](lead/outcomes.md) | OC1–OC6 真的用过以后（12-29）：一项成果一个会话负责到底、主会话和负责的会话各六句规则、给人看的五种状态、面板和入口；和前三份不一致的以它为准 |
| 自研 agent（第 31 批） | [`yagent/library.md`](yagent/library.md) | AL1–AL7 总览：现在缺什么、三层、和已有代码的关系、怎么接进 ycode、怎么保证对（第 0 步做完，其余没开工） |
| | [`yagent/protocol.md`](yagent/protocol.md) | MP1–MP14 协议层：消息的形状、要原样带回去的、三个协议各要什么、各家的差异表、协议和地址跟着模型走、换模型、缓存、出错、用量、文本任务换过来（写过原型） |
| | [`yagent/loop.md`](yagent/loop.md) | LP1–LP12 循环、会话文件、断了接着走、模式和审批、内置工具、提示词、压缩、接口、命令行程序 |
| | [`yagent/extend.md`](yagent/extend.md) | EX1–EX8 外挂：钩子命令（没答清楚就是拒绝）、MCP 客户端、技能、信任、以后的长驻插件 |

## 领域之间的依赖

```
T1（等待超时即失败）──► 之后每一步的自测才可信
C1 = 工作树第 1 步 ──► 工作树第 2 步（含 B1、B2）──► 第 3–5 步（含 A11）
A4（git 失败是错误）──► A5（重试）──► 工作树的列表和清理
G7（设置落盘）──► bot 第 1 步
G40 / G45（origin、权限继承）──► G41–G46（完成时唤醒）──► bot 第 4 步
C5（NET 车道、可取消）──► bot 第 3 步（POLL 车道、渠道宿主）──► 第 4 步（os/wss、飞书）
T6（大仓库基准）──► U、K 组的先后
U12 + S1（文档分析线程）──► lint 的后台计算
lint 的冲突标记规则 ──► F7（冲突解决）、工作树“更新到基线”
第 2 批（clients.c 稳定）──► 远程第 0 步
托盘和常驻（第 6 批第 2 步）──► 远程主机的常驻和登录时启动
G40–G46（多 agent，已做）──► 第 8 批的派出去的会话和调度；F6 ──► ACP 当主 agent 时能调度
第 6 批 bot 的数据 ──► 第 8 批第 6 步（bot 引用角色，改 bot 的表）──► 第 7 步（bot 和角色合一）──► 第 21 批（又分开，bot 重做）
第 8 批的调度 ──► 第 6 批第 5 步（bot 去项目里干活）
第 26 批（项目组）、第 29 批的问主人 ──► 第 30 批（主会话和清单；取代项目组的派活）
第 18 批的 YAgent ──► 第 31 批（自研 agent）；第 30 批 ──► 它的最后一步（接进 ycode）
```

## 所有设计都要守的

这些已经在 CLAUDE.md 里，这里只列和本组设计最相关的，评审时对照：

- 新的显示数据做成资源（`RK_*`），不加“请求 + 回复 + loading”。
- core 的耗时工作经 `os/sched.c`（车道表在 `core/lanes.c`） 的车道；loop 上不 `yb_run`、不读写文件。
- 每个队列、表、缓存有上限，旁边写明到上限时怎么办，并带计数。
- 解析外部输入的新代码都有 fuzz target（本组新增：`fuzz_lint`、`fuzz_checkers`、`fuzz_wtinclude`、`fuzz_cron`、`fuzz_telegram`、`fuzz_feishu`、`fuzz_pbwire`、`fuzz_ghnotify`、`fuzz_theme`、`fuzz_synlang`；YAgent（第 31 批）：`fuzz_dec`、`fuzz_encode`、`fuzz_session`、`fuzz_rule`、`fuzz_hook`、`fuzz_mcp`；远程：`fuzz_bridge_banner`、`fuzz_zc`，紧凑编码并进 `fuzz_wire`，libnpf 自带的 fuzz 目标接进 `tools/fuzz.sh`）。
- core 不发英文；界面不写英文字面量。
- 浮层和列表：不超出窗口、长列表虚拟化、在小窗口和多数据下截图看。
- 每完成一个plan，记得将plan/plan文件标记为完成
