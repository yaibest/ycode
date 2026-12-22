# 角色（第 8 批）

设计：[`docs/design/roles/`](design/roles/)。计划：[第 8 批](plans/08-roles.md)。

> **2026-12-23（第 21 批第 3 步）起角色和 bot 是两样东西**：角色是一次活由谁干、怎么干，没有文件夹和记忆；bot 的定义在它自己的记录里。下面写到“家”“作为 bot”“启用”的地方是拆开以前的样子，现在的见 [`bots.md`](bots.md) 的“第 21 批第 3 步”。`roles.json` 是版本 2：`enabled`、`sessions`、`bot`、`dispatch`、`model_free` 还读得进来，不再写；`agent` 可以为空。

## 第 1 步：角色本体（2026-12-01）

- **数据**：`<数据目录>/roles.json`（0600，可以手改），`{"roles": [...], "agents": {"<agent>": {"skill", "callable"}}}`。`core/agent/roles_json.c` 解析和写出（纯函数，`fuzz_roles`：解析任何字节，读出来的守规则，写出再读回一样）：id 是字母、数字、连字符，最长 32；名字不能空、不能有换行和 `/ . \ : @ "`，最长 64；背景最长 16 KB、擅长最长 200 字，超出的整个角色不收并说明原因（消息 id 一行一个，弹成提示）；同一个 id 第二次出现的不要；空字符串等于没设；最多 64 个。`agents` 里是隐含角色（每个 agent 本身）的“擅长”和“可以被派活”。
- **core**（`core/agent/roles.c`）：启动时读一次（读坏了保留原来的并提示）；`RK_ROLES` 从内存算（`_now`），形状和文件一样；`CMD_ROLE`：`YC_ROLE_SET`（blob 是一个角色的 JSON 对象，同 id 替换，名字不分大小写不能重）、`YC_ROLE_DELETE`、`YC_ROLE_AGENT`（某个 agent 的擅长和开关）、`YC_ROLE_BOT_AGENT`（12-12，bot 页标题栏的选择：s1 角色、s2 agent；换了 agent 就清掉它的模型、强度、速度，头像是旧 agent 的标志时换成新的，家里跟着它的会话跟到新的，见 `docs/bots.md` 的 P5）。写文件在 IO 车道上（同一个串行键，按顺序，先写临时文件再改名）。角色是引用：改了下次启动会话时生效。
- **线程的角色**：schema 21 给 threads 加 `role`；`EV_THREAD` 的 blob 带它，UI 的 `ui_thread.role`。新会话：草稿的选择里有 `"role"` 时，core 用这个角色的 agent，起始选项（模型、强度、速度）垫在草稿自己的选择下面（`yc_role_want`）。换人：`CMD_SET_AGENT` 的 agent 可以是 `role:<id>`；没说过话的会话直接换，说过话的照 G20 在下一条消息时换；续接身份变成“续接身份 + `#` + 角色”（没有角色时和原来一样，以前停放的会话还认得），同一个档案换角色就是换一个会话（J3）。
- **背景交给 agent**（J2）：Claude Code 用 `--append-system-prompt-file <数据目录>/run/role-<线程>.md`（0600，每次启动重写，续接时用的也是新的；和 MCP 的配置文件一样在 loop 上写，最多 16 KB）；Codex 是 `thread/start` 和 `thread/resume` 的 `developerInstructions`；ACP 没有系统提示，新会话（`session/new`）的第一条消息前面加 `[ycode role: 名字]\n背景\n[/ycode role]\n\n`。
- **界面**：设置的“角色”页（`views/roles.c`）：每个角色一行（agent 的名字、编辑、删除）、“添加角色…”打开对话框（名字、agent、模型、强度、最多允许、背景、擅长、四个开关）；下面一节“作为角色的 agent”，每个 agent 一个擅长的输入框（离开或回车时存）和“别人可以把活派给它”。**和设计的不同**：agent 的擅长和开关放在角色页而不是 Agent 页，两样东西在一处。输入框的 agent 选择块（草稿和说过话的会话的切换菜单）在 agent 下面列出角色，选了角色时块上显示角色的名字。
- 自测 ROLES（截图 `roles`）：存一个跑在 mock 上的角色，以它开一个会话：会话的 `role` 是它，mock 收到的第一条消息前面是背景。mock_acp 选回答方式前先去掉这段。单元测试 `test_roles`。

- **模式上限**（J1）：`CMD_SET_CONFIG` 设一个 id 里带 “mode” 的选项时，按 `yc_mode_rank`（从 `mcp.c` 挪成公用的）比较，高于这个会话角色的 `mode` 就拒绝并提示（`core-role-mode-ceiling`），草稿选的模式高于上限时换成上限。两边有一个名字不认识时不拦（没法比）。
- **谁说的**（J5）：每条用户消息的条目记下这一轮问的是谁（`title` 是 `role:<id>` 或 `agent:<id>`；G41 的报告仍是 `report`）。一个会话里出现过不止一个（只算已加载的条目，条目数变了才重数，`ui_thread.speakers`）时，用户消息下面一个不可点的小块“X 回答”，带厂商标志。换人时的说明用角色的名字（“从 Reviewer 换到 Mock agent”）。
- 自测 ROLES 还断言了上限（mock 的 “auto” 高于角色的 “ask”，被拒）和换回 agent 后的两段标注（截图 `roles-chat`）。

### 还没做（第 1 步里的）

- 模型、强度、模式上限从 agent 报告过的选项里选（12-02）：角色对话框按选的 agent 读 `RK_AGENTOPTS`（category `model`、`thought_level`、`mode`，分组的也展开，每项最多 64 个），有就是菜单（第一项“agent 的默认”；存着的值不在列表里时照原样显示），没有报告过或超过 64 个仍是输入框。自测 ROLES 的 `picked`。角色页每行的说明写明它为什么现在跑不了（12-02）：agent 不在、关掉了、没装，或者它要的变量 shell 里没有。
- **头像**（J1，12-02 补上）：角色的 `icon`（一个 agent 的 id：用它的标志）和 `color`（1–10：主题的 badge 颜色，0：按 id 算一个）进了 `ui_role`；`ui_role_avatar` 画圆底加标志或名字的第一个字（整个 UTF-8 字符，拉丁字母大写）。会话列表里有角色的会话用它代替 agent 的标志（bot 的会话也是）。12-02 补齐：画法进了 kit（`kit_avatar`、`kit_paint_avatar`，`ui_role_kit_avatar` 把角色转成它），`kit_chip`、`kit_menu_item`、`kit_setting_begin_ex` 都有 `.avatar`；于是角色页每行前面、输入框“执行者”菜单和 `@` 列表里的角色、消息下的“@名字”小块、多个角色说过话时的“由 X 回答”、活动条里它派出的会话行都画角色的头像（原来是它的 agent 的标志）。自测 DISPATCH 的 `chips` 要求小块画了头像，ROLES 照旧断言列表里的；截图 `roles`、`named-chips`（1100×600）看过。角色对话框“头像”一行：预览、颜色（`kit_select_field`，菜单项用 kit 新加的 `.badge` 色块）、“用它的 agent 的标志”开关。自测 ROLES 多断言了颜色存回来、列表里画了头像（截图 `role-dialog`）。
- 真实 agent 上验证：Claude 的 `--append-system-prompt-file`（帮助里它只出现在 `--bare` 的说明中）和续接时的行为、Codex 续接时换 `developerInstructions`。要用额度，先问用户。

## 第 2 步：派出去的会话（core 和基本的界面，2026-12-01）

- **driven**：schema 22 给 threads 加 `driven`（驱动它的会话）。`start_thread` 建的会话 `driven` = 发起者；这以前就有的 agent 启动的会话保持普通会话（只有 `origin`，不改它们）。`EV_THREAD` 的 blob 变成 `role \x1f driver`（没有 driver 时只有角色），UI 的 `ui_thread.driven`。
- **core 来拦**（J15）：发给有 `driven` 的会话的 `CMD_PROMPT`、`CMD_QUEUE` 一律拒绝并提示（`core-thread-driven`）；批准权限、停止照常。UI 上这类会话的输入框换成一条“由 X 调度：有话请对它说”，带“打开它”和“接管”，排队的消息不给编辑、移除、立即发送。
- **两个新工具**（J16，`mcp.c`）：`send_to_thread(thread_id, message, steer)`（经 `cmd_message`：空闲马上开始，在跑就排队或插话；ACP 插不了话时排队并在答复里说明）、`stop_thread(thread_id)`（同停止）；只对自己驱动的会话，别的拒绝。`list_threads` 里标“(you drive it)”。`start_thread` 的说明里写明它由你驱动。
- **来回的上限**（J17）：每个派出的会话记 `driven_turns`（内存里），`send_to_thread` 一次加一；到 10 次拒绝，主会话里加一条说明（`core-driven-cap`）；人在主会话里发消息时它驱动的会话全部清零。
- **接管**（J18）：`CMD_TAKEOVER` 清掉 `driven`、不再报告（`report_quiet`），主 agent 收到最后一条报告“The person took over thread N…”。
- **“等你”冒泡和会话列表**（J18、J19）：`EV_SUMMARY` 的 `base` 带上它驱动的会话里在等人的（0–15 位）、在跑的（16–31）、全部（32–47），子会话的摘要变了就再发一次主会话的。会话列表里派出去的会话不占行（`listed()`），主会话那一行的时间换成“N 个在跑”或“派出 N 个”，子会话等人时主会话那一行也算“等你”；侧栏的计数不重复算。
- 自测 DRIVEN（截图 `driven`）：mock Claude 的“drive it”：`start_thread` 一个（它的任务要批准，所以在等人）、`send_to_thread` 再派一轮（排队）、对不是自己驱动的会话被拒、`list_threads` 里有标记；子会话不占行、人发的消息被拒、主会话的“等你”计数、接管后主 agent 收到报告。

- **卡片和侧栏面板**（J19，12-01 补上）：主会话里 `start_thread` 的工具行（答复里的 “Started thread N”）画成一行卡片：“已派出 · 它的标题”，右边“等你”或“N 轮”，图标的颜色跟着它的状态（在跑时文字有扫光）；点一下在右侧打开它（`sub_view`，原生子 agent 的同一个面板：完整对话、只读，审批卡片能点），面板底部是“由 X 调度”和“接管”（面板里不再有“打开它”）。mock Claude 的 “drive it” 也像真的 Claude Code 一样把这次调用画成工具行和结果。自测 DRIVEN 断言了卡片和面板（截图 `driven-panel`，1100×600 里看过）。

### 还没做（第 2 步里的）

- **面板上方的列表**（12-02）：一个会话有两个以上子会话（它驱动的会话和原生子 agent，最多 24 个）时，侧栏面板上方列出：角色头像或 agent 的标志、标题、状态（在跑 / 停着 / 等你批准）和上次干活的时间、在跑时一个停止按钮；点一行面板换成它。最多 5 行高，多了滚动，只构建视口里的行。自测 CODEXSUB 的 `listed=2`。
- **窄窗口里盖在对话上**：会话区比 820 px 窄时面板不再并排（原来会超出窗口右边、气泡被裁），改成占满会话区，关掉就回到对话；宽度用并排时最后量到的（盖上以后会话区按内容缩，不能再用当下量的）。1100×600 截图看过。窗口在面板开着时变宽，要关掉再开才回到并排。
- **活动条**（12-02）：输入框上方的活动条也算它驱动的会话（“派出 N 个，M 个在跑”），展开后每个一行（标题、在跑 / 停着 / 等你批准），点一行在侧栏面板打开；只有派出的会话时也出现。自测 DRIVEN 的 `barred`（在面板打开之前看：窄的会话区里面板会盖住对话和活动条）。
- **列表和活动条里的 token**（12-02）：子会话的行在状态后面写它的上下文 token（`EV_USAGE` 发给所有窗口，`ui_thread.used`，和它自己标题栏的一样），没报告过的不写。自测 DRIVEN 的 `tokens`（子会话那时还在跑、没报告用量，测试给窗口里的副本填一个数，只测画出来）。“点名的小块”的截图 `named-chips` 在 1100×600 里看过。12-02 再补（J19 的其余）：主会话里的派遣卡片照设计写“状态 · 用时 · token”（在跑时是这一轮跑了多久，`started` 是 core 给的；token 是它的上下文），图标换成它角色的头像；面板上方的列表在跑时写“在跑 · 用时 · token”，停着写 token 和上次干活的时间；活动条的行也有用时。卡片展开看最近几步没有另做：点它就在侧栏打开完整对话（只读，审批能点），已经包含这些。自测 DRIVEN 的 `tokens` 也要求卡片写了（截图 `driven-card`，1100×600 看过）。

## 第 3 步：调度（2026-12-01，大部分）

- **点名**（J10）：输入框的 `@` 列表最前面是名字以输入开头的启用角色（agent 在的），有输入时也列 agent（隐含角色），最多 6 个，然后才是文件；↑↓ 跨两组。发送时 `ui_named_in` 在文字里找整词的 `@名字`（不分大小写，后面是空白、标点或结尾），最多 4 个，角色或 agent 的 id 一行一个放进 `CMD_PROMPT` 的 `s3`（草稿的第一条放进选择的 `"named"`）。core 的 `named_set` 记在线程上（`named[]`，人下一条消息时换掉），并生成给 agent 的说明（`yc_role_named_note`：被点名的是谁、跑在哪、擅长、上限；“人希望由它做，你不要自己动手；写能独立看懂的任务，`start_thread` 的 `role` 填它，有先后就等前一个的报告，派完结束这一轮”），只接在发给 agent 的文字后面（`cmd_prompt` 的待发文本），对话里显示的还是人的原话。
- **名册**（J13）：`yc_roles_roster`：启用、可以被派活、agent 在的角色，加上没关掉、可以被派活的 agent，按名字排序，一行一个（名字、id、agent、模型、强度、擅长、上限）。MCP 的 `initialize` 回复的 `instructions` 带前 16 行（按会话启动时生成），新工具 `list_roles` 给全部。
- **`start_thread` 的 `role`**（J14）：角色 id 或 agent id；用角色的 agent 和起始选项（`choices` 里加 `"role"`，`cmd_new_thread` 照第 1 步处理，模式取发起者上限和角色上限里更严的），没给 `worktree` 时用角色的默认值；任务末尾附“这个任务来自会话 N，需要背景就 read_thread”。**两个开关**（`yc_role_may_call`）：停用的、agent 不在的、没点名又不能被派活的、发起者的角色不能派活而这一个没被点名的，都拒绝并写明下一步（G51）。
- 自测 DISPATCH：存一个跑在 mock Codex 上的角色“Coder”，在 mock Claude 的会话里第一条消息点名它：mock 看到说明和名册（“(role ”），用 `role` 调 `start_thread`；子会话以 Coder 的身份跑在 mock Codex 上、由主会话驱动，报告回来。

- **点名的这一轮免批准**（J11）：`yc_ev_permission` 建好请求后问 `yc_permission_named`：这一轮人点了名、设置 `agents.namedNoAsk` 开（设置的 Agent 页，默认开）、请求的输入是带 `task` 和被点名的 `role` 的 JSON（Claude 的 `can_use_tool` 给工具的输入），每个被点名的角色一次，就用它的“允许一次”直接答掉（ycode 按人的设置代答，答过的请求照样留在对话里）。Codex 的 MCP elicitation 只有一句话，看不出参数，照旧问人。
- **兜底**（J12）：派不了（`agents.ycodeTools` 关着、主会话自己是被派出来的或由 agent 启动的、ACP 的 agent 不接 HTTP 的 MCP）时，带点名的消息不交给主 agent，由 ycode 用人的原话给每个被点名的开一个子会话（`direct_dispatch`：用角色，`origin` 是主会话，**不设 `driven`**、不报告，人自己的会话），主会话里一条说明。主 agent 这一轮结束了还没派给某个被点名的（`start_thread` 带它的 role 时记下）：加一条说明“agent 没有把这件事交给 X”，下面的“直接交给它”（`CMD_DIRECT`）照上面开子会话，**不自动派**。
- 自测 DISPATCH 也断言了这两样：mock Claude 先发一个 `can_use_tool`（`mcp__ycode__start_thread`），由 ycode 答掉、不留给人；在 mock ACP 的会话里点名（它不派）后出现说明、点了以后子会话出现且没人驱动；关掉 `agents.ycodeTools` 再点名，ycode 直接开子会话、主 agent 没有新的一轮。

### 还没做（第 3 步里的）

- **点名的小块**（12-02）：core 把这条消息点到的 id（一行一个）、`\x1f`、附给 agent 的说明存进用户条目的 `output`（随条目落盘）；对话里消息下面一排 “@名字” 小块（角色的 agent 的标志），后面 “附给 agent 的说明” 展开看原文（高度跟内容走，有上限、能滚动、能选中复制）。自测 DISPATCH 的 `chips`（截图 `named-chips`，还没在屏幕上看过：组跑完工作目录就删了）。
- **派不了时先说**（12-02）：草稿里点了名、而这个 agent 派不了活（`agents.ycodeTools` 关着、ACP 的 agent、会话本身是 agent 开的，同 core 的 J12）时，输入框上方一行“这次由 ycode 直接交给 X，开一个它自己的会话”；草稿里没有 `@` 时不扫。自测 DISPATCH 的 `hint`。

## 第 4 步：技能（第一段：看，2026-12-01）

- `core/agent/skillmd.c`：`SKILL.md` 的 frontmatter（只看开头 8 KB）：第一行 `---` 到下一个 `---`，宽松地读 `name`、`description`（一行、带不带引号，或 `|` / `>` 折叠块拼成一行）、`disable-model-invocation`、`user-invocable`；值太长就截（不截在字符中间），控制字节换成空格；带 BOM、CRLF 都行。纯函数，`fuzz_skillmd`（跑出过一次折叠块里的控制字节，已修）。单元测试 `test_skills`。
- `RK_SKILLS`（按 root，IO 车道，`core/agent/skills.c`）：要扫的目录和谁读它们由 loop 算好作为 extra 传进去（`yc_skills_dirs`：agent 目录是 loop 的）：总目录 `~/.agents/skills`（Codex、OpenCode 自己读）、`~/.config/opencode/skills`、每个 Claude / Codex 档案的 `<home>/skills`（默认 `~/.claude/skills`、`~/.codex/skills`）、项目的 `.agents/skills` 和 `.claude/skills`。每个带 `SKILL.md` 的子目录一个技能；同名的合成一行，看得到它的 agent 合起来；记下是不是链接、指向哪里。`.` 开头的跳过（`.system`、以后 ycode 的临时目录）。最多 512 个，多的计数。HOME 取 core 捕获的登录环境的。
- 设置的“技能”页（`views/skillsview.c`）：说明、搜索框和按 agent 过滤在列表上面（不在滚动区里），列表 `cui_virtual_list`（每行 46，最高 520），一行：名字、说明和路径（`~` 缩写、中间省略）、看得到它的 agent 的标志（只画标志，文字留给说明）、“链接”。
- 自测 SKILLS 用假的 HOME（`tests/run.sh` 建 `$WORK/home`：总目录里一个、Claude 的目录里一个指向它的链接、Codex 自己的一个）：列出 2 个（截图 `skills`）。**本批之后的技能自测都这样，不碰真的 home。**

- **装和删**（J31，`core/agent/skillinstall.c`，`CMD_SKILL`）：技能页的“添加技能…”：git 地址（`git clone --depth 1`，NET 车道，120 秒，`GIT_TERMINAL_PROMPT=0`）或本机文件夹（复制，不跟随链接、跳过 `.git`，最多 2000 个文件 / 64 MB），先放进目标目录下的 `.ycode-tmp-<n>`（全局：`~/.agents/skills`；只给项目：`<项目>/.agents/skills`，会写进仓库，开关上写明）。读它的 `SKILL.md` 定名字（不能带路径字符），列出文件（最多 300 个，脚本：可执行或常见脚本扩展名，标出来），`EV_SKILL_STAGED` 回给发起的窗口，弹确认：去哪、`SKILL.md`、脚本先列、其余计数。“安装”才改名到 `<目标>/<名字>`（已有同名：拒绝），全局的给每个 Claude 档案的 `skills/` 建指向它的链接（Windows 是 junction）：那里已有不是链接的同名文件夹（冲突）或指向别处的链接，都不动，提示出来。记在 `<数据目录>/skills.json`（路径、来源、建过的链接；先写临时文件再改名，和 skills.json 的写入在同一个串行键上）。“取消”删掉暂存的。**删除**只对 `skills.json` 里有的：删它建的、仍是链接的链接，文件夹进废纸篓；不是 ycode 装的只有“显示”。启动时清掉总目录里残留的 `.ycode-tmp-*`。`RK_SKILLS` 的行带 `ours`（worker 读 `skills.json`，不在 loop 上读）。
- **停用和角色自己的技能**（J32、J33，`core/agent/skillsoff.c`，2026-12-01）：技能页每行一个开关，停用的名字记在 `<数据目录>/skills-off.json`（最多 256 个，到上限拒绝并提示；IO 车道写，先写临时文件再改名），对之后的每个会话生效。IO 车道上扫一份目录（每个技能的名字和文件夹，最多 1024 项；启动时、登录环境就绪时、装和删之后各扫一次，同时只跑一个，期间又有变化就结束后补扫）。角色设了 `skills` 白名单时，目录里不在名单上的也停用（项目里的技能不在这份目录里，白名单管不到它们）。“添加技能…”多了“给谁用”：选一个角色就装进 `<数据目录>/roles/<id>/skills/`，不进总目录、不给 Claude 建链接；扫描时给这样的角色建一个 Claude 插件目录 `roles/<id>/plugin`（`.claude-plugin/plugin.json`，`skills` 是指向 `../skills` 的链接）。启动会话时：
  - Claude：`--settings '{"skillOverrides":{"<名字>":"off"}}'`，有角色自己的技能再加 `--plugin-dir`（技能名变成 `ycode-role:<名字>`）。都只对这次会话有效，不写 Claude 的文件。
  - Codex：`thread/start` 的 `config.skills.config = [{path: <SKILL.md>, enabled: false}]`（和 MCP 库合在同一个 `config` 里），角色自己的技能在 `thread/start` 之前发 `skills/extraRoots/set`（每个会话一个 app-server，只影响它）。
  - ACP：不能停用；角色自己的技能在第一条消息的 `[ycode role]` 段里列出来（名字、说明、`SKILL.md` 的路径，每个角色最多 32 个），agent 用它自己的工具去读。
  - 2026-12-01 用 Claude Code 2.1.319、codex 0.172.0 实测过：`--settings` 停用后 `initialize` 列出的命令少了这两个；`--plugin-dir` 列出 `ycode-role:zzprobe`；Codex 带 `skills.config` 的线程答“没有这个技能”，不带的答“有”；`~/.claude/settings.json` 和 `~/.codex/config.toml` 前后不变。
  - 自测 SKILLOFF（假 HOME，两个只允许 `own` 的角色）：停用 pdf（截图 `skills-off`），给 rev 装一个它自己的技能（文件夹和插件目录都在），mock Claude 拿到的 `--settings` 停用 pdf、`--plugin-dir` 里有 newone，mock Codex 的 `skills.config` 停用 pdf、没有停用 own；mock ACP 的 rev3 第一条消息里列出了它的 acpone。
- 自测 SKILLS 也断言了：在假的 HOME 里从一个本机文件夹（带一个可执行脚本）添加，确认框里有它（截图 `skills-confirm`）、装好后列出 3 个且 Claude 的目录里有链接、删除后回到 2 个且链接没了。

### 还没做（第 4 步里的）

- **监视技能文件夹**（12-02）：`RK_SKILLS` 有订阅时（`res.c` 的 `WATCH_SKILLS`，计数），`skills.c` 用 `uv_fs_event` 盯着每个存在的技能文件夹（家目录下，不在任何 root 里，所以不走 root 的监视），有变化 300 ms 后重读；最后一个订阅走了就关掉（每个监视单独分配，关完释放，再订阅不会碰到还在关的）。自测 SKILLS 手建一个技能文件夹，等它出现在列表里（`watched`）。
- **更新**（12-02，J31）：ycode 装的技能一行多一个“更新”（`CMD_SKILL` 的 `UPDATE`）：在它的文件夹里 `git fetch --depth 1 origin`（NET 车道，可以取消），比 `HEAD` 和 `FETCH_HEAD`；一样就说“已经是最新的”，不一样就把 diff（最多 64 KB，多了截断并说明）和改动的文件（脚本按扩展名标出）用 `EV_SKILL_STAGED`（`i2` 1）给确认框，标题“更新 X？”；确认后 `UPDATE_APPLY`：先看 `git status`，改过就不动并说明（免得冲掉手改的），干净就 `git reset --hard FETCH_HEAD`。不是从 git 装的（复制来的文件夹）说没有地方可以更新。装的来源多认 `file://`（本机的仓库）。自测 SKILLUPDATE：两次运行，中间给源仓库加一个提交（截图 `skill-update`）。
- **指向别处的链接问要不要换**（12-02）：装进总目录时，暂存那一步看每个 Claude 档案的技能文件夹里有没有同名、指向别处的链接，有就在暂存的文件列表里加一行 `#link \t 位置 \t 指向`；确认框列出它们（警告色）和一个默认不勾的“换成链接到这个技能”；勾了 `INSTALL` 的 i2 是 1，装的时候先删掉那个链接再建 ycode 的（记进 `skills.json`，删除技能时一起删）。不勾照旧：留着、装完说一句。自测 SKILLS 的 `asked`（run.sh 先放一个指向别处的 newone 链接，勾上后它指向总目录里的）。
- **正在跑的 agent 自己报的技能合进表**（J30，12-02）：Codex 的 `skills/list`（启用的，路径去掉 `/SKILL.md` 当文件夹，来源是 pluginId 或 scope）、Claude 的 `initialize` / `commands_changed` 里不是内置的（2.1.319 的 `builtin` 字段；老版本按说明末尾没有括号算内置），驱动用 `yc_skill_report_add` 拼成行交给 `yc_skills_reported`，core 按 agent 记最近一份（内存里，最多 16 个 agent、每个 64 KB，满了换掉最旧的；同样的再来不重算）。`yc_skills_dirs` 把它们作为 `#rep` 行交给 IO 车道（最多 256 行），扫描时：表里已有这个名字的标“X 报告有这个技能”（它的标志也加上）；没有的，Codex 的一律成一行，Claude 的只在来源不是 “(user)” / “(project)” 时成一行（那两种这里本来就扫，扫不到的是自定义命令，不是技能），比如 “(claude.ai sync)”、插件的；说明里的来源括号去掉，放在“报告”那一句后面。实测（2.1.319）：`initialize` 的 97 个命令里 30 个 “(user)”、13 个 “(claude.ai sync)”。自测 SKILLREP（mock Claude 报 pdf (user)、synced-skill (claude.ai sync)、code-review (user)；mock Codex 报 mock-skill；截图 `skills-reported`）。
- J32 按会话停用、J33 按角色限定：要先在真实的 Claude（`--settings` 里的 `skillOverrides`、`--plugin-dir`）和 Codex（`thread/start` 的 `config` 里的 `skills.config`、`skills/extraRoots/set`）上核对，会用额度。

## 第 6 步：bot 引用角色（2026-12-01）

- schema 23 给 `bots` 加 `role_id`。新建 bot 时同时建一个角色（`yc_role_for_bot`：名字是 bot 的名字，重名时加 “ (bot)”；agent 是选的那个；背景是填的人设；不开工作树、不能被别人自动派活），bot 记下它的 id，**不再写 `SOUL.md`**。bot 文件夹里的会话以这个角色跑（`cmd_new_thread`：agent 取角色的，`t->role` 是它），人设就作为系统提示交给 agent（J2），换了项目也跟着走。`AGENTS.md` 去掉 SOUL.md 那一节，写“你是谁由主人写好，随系统提示给你”（`yc_bot_agents_md_ex` 的 `by_role`）。
- 以前的 bot（`role_id` 为空）照旧用 `SOUL.md`；角色被删了的也退回这样。`bots` 表里的 `agent`、`model`、`mode` 三列先留着（以前的 bot 要用），没有删列。
- `EV_BOT` 的 `s4` 是它的角色；bot 的自动化对话框底部多一个“它是谁…”，打开角色的编辑框。
- 自测 BOT 改成断言：`AGENTS.md` 里没有人设原文而是“随系统提示给你”、没有 `SOUL.md`、bot 有一个叫 Daily 的角色。

## 第 7 步：bot 和角色合一（2026-12-02，设计 J7）

- **一个东西**：界面上只有 bot，代码里还叫 role（`roles.json`、`RK_ROLES`、`CMD_ROLE`、`t->role` 都不改名）。`bots` 表的一行是这个 bot 的**家**（文件夹、项目、暂停、自动化挂在上面），用 `role_id` 指着它，一个 bot 最多一个家。
- **`sessions`**（`roles.json` 里只在关掉时写 `"sessions": false`，读的时候没有就是开）：关掉的不进输入框的执行者菜单、切换菜单、`@` 列表（`composer.c`），不进名册，`yc_role_may_call` 拒绝（“只在自己的家里干活”）；`cmd_new_thread` 里草稿选了它、而这个项目不是它的家时不用它。单元测试 `test_roles` 断言写出再读回不变。
- **`bot`**（12-10）：关掉就只是角色，不显示成 bot（侧栏、bot 页、家、自动化）；总开关 `bots.enabled` 默认关时所有角色都这样。见 `docs/bots.md` 的“默认关闭，和‘只是角色’”。
- **家按需建**：`CMD_BOT_CREATE` 的 `s4` 是一个 bot 的 id 时给它建家（名字和 agent 取它自己的；已经有家、找不到、agent 不在都拒绝并提示）。“新建 bot…”（`s1`–`s3`）照旧建 bot 加家：名字和任何 bot 重名就拒绝（不再加 “ (bot)”），建出来的定义不能被自动派活、默认开工作树。建家失败时 bot 本身留着（就是一个没有家的 bot）。
- **名字跟着走**：`YC_ROLE_SET` 之后 `yc_bot_role_changed`：家的名字（`bots.name`，也是 `AGENTS.md` 的标题）和它的项目名（新的 `yc_project_rename`，`yc_store_rename_project`）跟着 bot 改。`YC_ROLE_DELETE` 先 `yc_bot_role_gone`：有家就连家一起删（文件夹进废纸篓）。`CMD_BOT_DELETE` 现在是“拆掉家”：bot 留着。
- **迁移**（`yc_bots_load`，启动时，在读完 `roles.json` 之后）：角色不在了的当成没有角色；没有角色的在 IO 车道读 `SOUL.md`，回到 loop 上 `yc_role_for_bot(..., suffix_if_taken)` 建一个，重名时加 “ (bot)”；有角色、名字是 “X (bot)” 而没有别的叫 X 的，改回 X；最后家的名字跟着 bot。`bots` 的 `agent`、`model`、`mode` 三列留着不删（老版本回退时要读），家的 agent 一律取它的 bot 的（`agent_of`）。
- **改了 bot 的 agent，家里已有的会话跟着换**（12-04，用户发现 bot 换成反重力后主会话还显示 Claude Code）：`yc_bot_role_changed` 调 `yc_bot_threads_follow`（`core.c`）：家里角色是这个 bot 的（或没有角色的老会话）、不是子会话的，照 `CMD_SET_AGENT role:<id>` 的规则换：没说过话的立即换，说过话的记成下一条消息换（G20，`agent_next`）；没加载的会话只记下选择，不为它读条目。窗口不能给 bot 的会话发 `CMD_SET_AGENT`，所以输入框的 agent 块（不可点）有 `agent_next` 时显示下一条消息的 agent。别的角色在家里开的会话不动。自测 BOT 的 `follows`。
- **界面**（`views/roles.c`）：设置里的“角色”页改名“Bot”，下面一节“agent 本身”每行多一个“复制成 bot”（打开新 bot 的对话框，agent 和擅长预先填好）；每行的说明标“有家”、“只在家里”。对话框多了“在别的会话里使用”开关和“家”一节：没有家时一个“给它建家”；建家期间“正在建它的家…”；有家时路径（`~` 缩写、中间省略）、“打开”（关掉设置，选中它的项目、开一个草稿）、“自动化…”、“拆掉它的家”（先确认）。删除一个有家的 bot 先确认。**对话框保存时以它读到的那份 JSON 为底**，只改对话框里有的字段：以前保存会把对话框里没有的 `skills`、`mcp`、`mcp_only` 清掉（12-02 发现的，一并修了）。自动化对话框底部的按钮改叫“编辑 bot…”（`ui_role_open`）。
- 自测 ROLES 加了 `kept`（手写进去的 `mcp` 在对话框保存后还在）、`hidden`（关掉 `sessions` 后 `@Reviewer` 认不出来）、`homed`（给它建家：项目名是它的名字、有 `AGENTS.md`、没有 `SOUL.md`；截图 `role-home`，对话框滚到底）、`renamed`（改名后家的名字和项目名跟着变）、`down`（拆掉家，bot 还在）、`deleted`（再建家后删 bot，家一起没了）。自测 BOT 第二次运行前 `run.sh` 从 `roles.json` 删掉它的角色、在它文件夹里放一个 `SOUL.md`，第二次运行断言 `moved`：又有了一个叫 Daily 的 bot，背景是 `SOUL.md` 的内容。

## 派活时的模型和强度（12-04）

- **`start_thread` 的 `model`、`effort`**（`mcp.c`，取值由 `roles.c` 的 `yc_role_start_choice` 决定）：可选；放进新会话的起始选项（`model`、`thought_level`），和草稿的选择走同一条路（Claude 是 `--model` / `--effort`）。
  - 模型必须是目标 agent 报告过的（`yc_agent_opts_of`，档案在报告前用它自己的模型表）；不对就拒绝，回复里列出可选的值；从没报告过也拒绝（“先别填”）。
  - 强度报告过就校验；没报告过就照原样交给 agent：强度是它上一个会话那个模型的档位，换了模型可能不同或没有（实测 mock 第一轮时 `get_settings` 还没答，强度未知）。
  - 交给 bot：bot 自己设了模型或强度时，要换成别的，需要 bot 打开“派活的人可以换它的模型和强度”（`roles.json` 的 `model_free`，默认关）；没设的随便填。bot 自己的值仍由 `yc_role_want` 垫在下面（只补没给的）。
  - 交给 agent 本身：没填时用人在“agent 本身”那一行选的默认（`roles.json` 的 `agents.<id>.model` / `effort`；`YC_ROLE_AGENT` 的 `s3`、`s4`，发的时候四样一起发）。
- **名册**：短名册（MCP 的 instructions）每行带 bot / agent 的默认模型和强度，bot 设了且不许换的标 “its model and effort fixed”；`list_roles`（`yc_roles_roster_ex(.., true)`）每行下面再列可选的 `models:`、`efforts:`（每类最多 24 个，多的计数）。
- **界面**：设置“Bot”页“agent 本身”每行的第二行：模型和强度合在一个选择框里（菜单里先列模型、再列强度，第一项“agent 的默认”；没报告过时一行灰字说明），旁边是“擅长”。两样都放在名字下面单独一行（放在名字右边时 900×700 里会把名字挤掉、开关挤出窗口）。每行的选项各自缓存（`ROW_OPTS`，按 agent 和资源版本解码，第一次显示时分配）。bot 对话框多了“派活的人可以换它的模型和强度”开关。
- 自测 PICKMODEL（mock Claude “pick models”，先说一轮让强度报告出来）：名册里列出模型、错的模型和强度被拒、按要求的模型和强度启动（`mock-claude-starts` 里 `model=default effort=high`）、没填时用“agent 本身”设的默认（`model=small`）、设置页那一行显示它（截图 `agent-models`，900×700 和默认大小都看过）。单元测试 `test_roles`、`fuzz_roles` 覆盖 `model_free` 和 agent 的模型、强度读写一致。
- DISPATCH 自测原来就时好时坏（12-04 在改动前的 HEAD 上 3 次失败 2 次：`as_role=0 reported=0`，等报告超时），不是这次引入的，12-05 查过：复现不出来，等待放宽到 60 秒并在超时时打出诊断，见 `docs/testing.md` 的“偶发的失败”。

## agent 之间的消息按卡片显示（J60a，第 12 批第 2 步，2026-12-05）

- **core 存结构**：一条来自别的会话的消息，在用户条目的 `input` 里放一个卡片数组（JSON，`core.c` 的 `yc_card_json`）：`kind`（`report` 报告、`task` 任务、`more` 追加的指令、`taken` 人接管了）、来自哪个会话（`thread`、`title`、`role`、`agent`）、那边生效的模型和思考（取自 `config_now`，J59）、上下文（`used` / `size`）；报告还有结束方式（`end`：done / error / stopped / waiting）、这一轮用时（`secs`，`state.c` 结束一轮时记在 `last_turn_secs`）、工作树和分支（只在它有自己的工作树时写）、改过的文件数；`ended` 是 core 的时间；`body_at` / `body_len` 是正文（子会话最后一段回复，或任务原文）在条目文字里的位置，截断时 `cut` 是原长。正文不另存一份。
  - 报告：`mcp.c` 的 `report()` 交出回复在它文字里的位置和文件数，`yc_queue_report(t, text, &card)` 合并时把后来的卡片接在数组后面、`body_at` 加上前面文字的长度。任务：`yc_new_thread` 用发起者做卡片；追加的指令：`yc_driven_send`；人接管：`take_over`。经 `msg_cards`（和 `msg_from` 一样的静态量）进队列条目的 `cards`，出队时 `cmd_prompt` 把它放进用户条目的 `input`（有附件时不放：两者不会同时有）。
  - 队列存盘时带上 `cards` 和 `reports`（之前重启后报告变成普通消息、不再合并；`notify` 等其余的链状态留给 J56）。
- **界面**（`views/msgcard.c`，读卡片在 `views/msgcard_data.c`，纯函数，`fuzz_msgcard`）：`chat.c` 画用户条目前先问 `ui_msgcard_item`，有卡片就不画人的气泡。每张卡片：
  - 头一行（窄时换行，不挤出去）：角色的头像或 agent 的标志和名字（任务、追加的指令写“来自 X”），种类，结束方式（完成绿、出错红、在等你黄），模型 · 思考，用时，上下文（`kit_count_text`）；
  - 有工作树时一行分支和改过的文件数；
  - 正文用 `cui_markdown`，折叠时高 200、“展开全部”后最多 560、在自己的滚动区里，高度取上一帧量到的内容高度和上限里较小的那个，`kit_fold_progress` 动画；截断的写“只显示到这里（全文 N），其余在它的会话里”；
  - 一行操作：展开 / 收起、“查看完整对话”（它驱动的子会话，侧栏面板）或“打开‘X’”（任务卡片：去发起它的会话）。
  - 所有卡片之后一次“发给 agent 的原文”（条目文字原样，自己的滚动区）。
  - 读出的卡片按（线程、seq、两段长度、input 的 hash）缓存 16 条，不每帧解析；展开状态最多记 64 个。
  - **第一帧不能用上限当高度**：正文的滚动区第一帧还没量到内容（`content_h` 是 0），原来取折叠的上限 200。8 张只有一行正文的卡片因此一帧里高出约 1400，停在底部的对话那一帧整个是空白（8 张合并的报告、900×700 里看到的，之后约 1.4 秒才回来）。现在第一帧按正文的行数估（`body_guess`），上限照旧。条目量到之前的估计高度也按卡片算（`ui_msgcard_estimate`，`chat.c` 的 `est_height` 用它），不按发给 agent 的整段文字。截图 `report-card-0/1/2`（手动：`YCODE_TEST_CARDS=8 YCODE_TEST_CARDS_SHOTS=1`）。
  - 没有卡片的旧报告（`title` 是 `report`）：去掉第一行固定的英文前缀，其余按 Markdown 画在一张卡片里，头上写“来自 ycode 的报告”。
  - 重做到这一轮（`ui_revert`）时，卡片不当附件放回输入框（`ui_msgcard_is`）。
- `count_text`、`duration` 挪进 kit（`kit_count_text`、`kit_duration_text`）。
- 自测 REPORTCARD（第 8 组）：mock Claude “report cards” 开三个 mock ACP 子会话，其中一个回 Markdown（“quick rich markdown”，mock ACP 先等 1 秒），三份报告在它这一轮里到、并成一条：断言 3 张卡片、正文是 Markdown 的那张有用时、每张有模型 / 思考 / 时间 / 完成、子会话里的任务是来自主会话的卡片、都画出来了（截图 `report-card`、`task-card`；1100×600、900×700 也看过）。

## 人对被调度的会话说话、“还给它”（J53，第 12 批第 6 步，2026-12-08）

- **J15 的“一律拒绝”去掉了**：人发给被调度会话的消息（`CMD_PROMPT`）照常进它，空闲就开始，在跑就排队或插话；队列的编辑、删除、立即发送也放开了。core 把人说的话记在线程上（`t->said`，最多 `YC_SAID_MAX` 2 KB，超出截断并标“[…]”），清零它的 `driven_turns`（J17：问过人了）。
- **转告主会话**：子会话下一次报告时（`mcp.c` 的 `yc_mcp_turn_ended`），先排一条“人对会话 N 说了”（卡片种类 `said`，正文是原话），紧接着是这一轮的报告；两条进同一条合并的消息，主会话只被唤醒一次。被接管时丢掉没转的话（之后不再报告）。
- **接管**记下当时的轮次（`threads.taken`，schema 31）。**还给它**（`CMD_HANDBACK`，要条目，先读进来）：`driven` 恢复成发起它的会话（`origin`），重新报告、计数清零，主会话收到一条“交还”（卡片种类 `back`）：接管期间人发了几条、它做了几轮、最后一段回复（2 KB 以内）。
- **界面**：被调度的会话也有输入框，上面一行“由 X 调度；你在这里说的话它也会知道”和“接管”（侧栏面板里那一条照旧，没有输入框：说话在它自己的会话里）；接管了的会话上面一行“你从 X 那里接管了这个会话”和“还给它”（`EV_THREAD` 的 blob 多一段：可以还给的那个会话）。
- **自测**：DRIVEN 原来断言“人的话被拒”，改成“人的话进了子会话”；新的 DRIVENTALK（第 8 组）：子会话在等审批时人对它说话（排着）、批准后主会话收到“人说了”加报告、接管再还回去（截图 `driven-talk`、`taken-over`）。

## 子会话中途回话、报告里的 git、报告节流（J57、J58，第 12 批第 7 步，2026-12-08）

- **`tell_driver(message, wait)`**：只列给被调度的会话（`driven > 0`，`send_tools` 加在工具表末尾）。每轮最多 `YC_TELLS_MAX` 3 次（`t->tells`，轮开始时清零），超出拒绝并让它把剩下的写进这一轮的回复。
  - `wait = false`：记在 `t->told`（同 J53 的 `said`，2 KB 上限），跟着这一轮的报告走，卡片种类 `progress`，排在“人说了”之后、报告之前；不单独唤醒。
  - `wait = true`：给主会话排一条“会话 N 在问你（问题 Q）”，卡片种类 `ask`，**立即唤醒**（`yc_queue_ask`，不受下面的节流）。这次 HTTP 调用挂着（`conn.held = 5`），`t->asking = Q`。主会话用 `send_to_thread(thread_id, message, reply_to = Q)` 回答：答复直接作为工具结果回到子会话这一轮里，不另开一轮。不带 `reply_to` 的消息照常排队，问题继续挂着；`reply_to` 对不上的拒绝并说明。等 `YC_ASK_WAIT` 10 分钟（测试 `YCODE_ASK_WAIT_SECS`）没人答，回“没人回答，按你的判断继续，并在回复里写明你的假设”；子会话这一轮先结束了（被停），挂着的回“这一轮已经结束”。问题号只在这个进程里有效：重启时挂着的按 J50 算这一轮中断。
  - **让出名额**（G46）：`t->asking` 的会话不计入 `agents_working`；挂起时调一次 `yc_queue_room`，等名额的会话可以走。答复到了要先有名额（`yc_agents_room`），没有就继续挂着、由 MCP 的 100 ms 定时器在有名额时交出去。
  - **成环**（G47）：`waits_on(a, b)` 沿着现在挂着的等待走（`wait_thread`：调用者 → 被等的；问题：子会话 → 它的主会话，深度最多 16）。`wait_thread` 等一个正在问自己的子会话、`tell_driver(wait)` 问一个正挂着 `wait_thread` 等自己的主会话，都立即返回错误并写明下一步。
- **报告里的 git 事实**（J58）：子会话这一轮结束时，报告**当时就做好**（最后一段回复、用量、卡片都是这一轮的：子会话排着的下一条可能马上开始），留在 `t->held_report`；同时在 GIT 车道跑 `git status --porcelain`（数行，输出最多读 1 MB）和有工作树时的 `git rev-list --count <wt_base>..HEAD`（30 秒，`GIT_OPTIONAL_LOCKS=0` 由 `yb_run` 加）。结果到了就把一行“Git: N 个文件改了没提交；分支上 M 个提交”插进报告（卡片加 `dirty`、`ahead`，正文位置随之后移）再排进主会话；`YC_FACTS_WAIT` 5 秒没到就照发、写“没算出来”（卡片 `git_late`）。退出时（`yc_mcp_stop`）和下一轮又结束时，还在等的照发；线程删除时丢掉（`yc_mcp_forget`）。卡片上显示“分支上 M 个提交”“N 个文件未提交”（警示色）。
- **报告节流**（J58）：主会话一轮结束（`t->ended_at`）后 `YC_REPORT_THROTTLE` 20 秒内到的报告先攒着（`t->wake_at`，单独的 `throttle_timer`，测试 `YCODE_REPORT_THROTTLE_SECS`），到时一起唤醒；主会话在跑时照旧合并。不受节流的：问题（`ask`）、人做的事（接管 `taken`、交还 `back`，用 `yc_queue_now`）、人自己发的消息。
- **计数**：`RK_STATS` 多一行 `chain \t 被攒着的报告 \t 问题 \t 答复 \t 等名额的次数 \t 现在在跑的 agent`。
- **自测** TELLDRIVER（第 8 组，`YCODE_REPORT_THROTTLE_SECS=4`）：mock Claude 在工作树里开一个 mock Claude 子会话；子会话提交一个文件、再留一个没提交的，`tell_driver` 一次进展、一次问题（挂着）、再一次进展，第四次被拒；主会话被问题唤醒后 `wait_thread` 子会话被拒（成环）、在子会话挂着时再开一个子会话（`agents.startedAtOnce` 设为 2，没有等名额）、普通消息排队、错的 `reply_to` 被拒、再回答。断言：进展卡片（两条合在一起）在报告前、问题卡片、报告里有子会话的回复和 `ahead=1`、`dirty>=1`，`chain` 行的攒着、问题、答复都至少 1，等名额 0（截图 `tell-driver`）。
- 做的时候踩到的：最初报告是等 git 结果回来才做的，子会话排着的下一条已经开始了，“最后一段回复”取成了新一轮的（空）。所以改成结束时就做好、只把 git 那一行后填。

## 跨项目派活（J55，第 12 批第 8 步，2026-12-08）

- **人来定 bot 能去哪**：bot 对话框“家”一节的最后一段“可以去的项目”：“所有项目”开关，关着时是可搜索的勾选列表（`cui_virtual_list`，最多 240 高，路径中间省略）；只列添加过（确认过信任）的项目，不列 bot 的家；最多勾 256 个（`PJ_MAX`、core 的 `BOT_PROJECTS_MAX`）。随“保存”发 `CMD_BOT_PROJECTS`（`{all, ids}`），存在 `bots.projects`（schema 18 留的列，不加迁移）；`EV_BOT` 的 blob（J51 的设置）里多一个 `"projects"` 带回来。
- **范围每次调用时判断**：`mcp.c` 的 `reaches(caller, project)`：自己的项目；调用者是 bot 家里的会话（`home_bot`：没有工作树）时，再加 `yc_bot_may_go`（“所有项目”是除别的 bot 的家以外的全部，否则列表里的；项目删了就不算）。`visible()` 用它，所以 `read_thread`、`wait_thread`、`send_to_thread`、`stop_thread` 一并按它（会话 id 全局唯一，`read_thread` 不另加 `project`）。人改了列表，下一次调用就按新的。
- **`project` 参数**：`start_thread`、`list_threads` 加 `project`（id 或名字；名字先按原样、再不分大小写匹配，只在能去的里找）；去不了或没有就拒绝，bot 家里的会话会附上能去的列表。`start_thread` 的这一项先于角色检查，拒绝说的是项目。子会话建在目标项目里，从那个项目的 HEAD 开（不带发起者的 `from`），默认开工作树；任务里写“来自项目 X 的会话 N”，报告头写“在项目 X”。
- **`list_projects`**：只给 bot 家里的会话（和记忆工具一起列）：id、名字、路径、在跑的会话数；家排第一，最多 300 行。没有分支：取分支要跑 git，不在 loop 上做。
- **目标项目的会话列表**：被另一个项目的会话驱动的会话，在它所在项目的组里，项目自己的会话下面有一行“由 X 派来（n）”（X 是驱动它的会话所在的 bot，否则是那个会话的标题），子会话缩进一级（`KIT_CHILD_INDENT`）挂在下面，点开就是被调度会话的对话页（J53 的说话、接管、停止都在）。在驱动者那边照旧由驱动者那一行计数。
- **自测** CROSSPROJECT（第 8 组，`run.sh` 先建第二个仓库）：bot “Roamer” 家里的 mock Claude 会话三次去另一个项目：没列时被拒（`list_projects` 在工具里）；列上后 `list_projects` 有它、子会话开在那里、`list_threads` 能看到；再去掉后同一个令牌又被拒。那个项目的列表画出“由 Roamer 派来”，报告写了项目名；截图 `cross-project`、`cross-dialog`（900×700 看过）。
- 踩到的：测试里 bot 叫 “Far”，它的家（项目名也是 Far）和要去的 “far” 不分大小写相同，名字先撞上了家。所以名字先按原样匹配。
