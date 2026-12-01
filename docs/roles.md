# 角色（第 8 批）

设计：[`docs/design/roles/`](design/roles/)。计划：[第 8 批](plans/08-roles.md)。

## 第 1 步：角色本体（2026-12-01）

- **数据**：`<数据目录>/roles.json`（0600，可以手改），`{"roles": [...], "agents": {"<agent>": {"skill", "callable"}}}`。`core/agent/roles_json.c` 解析和写出（纯函数，`fuzz_roles`：解析任何字节，读出来的守规则，写出再读回一样）：id 是字母、数字、连字符，最长 32；名字不能空、不能有换行和 `/ . \ : @ "`，最长 64；背景最长 16 KB、擅长最长 200 字，超出的整个角色不收并说明原因（消息 id 一行一个，弹成提示）；同一个 id 第二次出现的不要；空字符串等于没设；最多 64 个。`agents` 里是隐含角色（每个 agent 本身）的“擅长”和“可以被派活”。
- **core**（`core/agent/roles.c`）：启动时读一次（读坏了保留原来的并提示）；`RK_ROLES` 从内存算（`_now`），形状和文件一样；`CMD_ROLE`：`YC_ROLE_SET`（blob 是一个角色的 JSON 对象，同 id 替换，名字不分大小写不能重）、`YC_ROLE_DELETE`、`YC_ROLE_AGENT`（某个 agent 的擅长和开关）。写文件在 IO 车道上（同一个串行键，按顺序，先写临时文件再改名）。角色是引用：改了下次启动会话时生效。
- **线程的角色**：schema 21 给 threads 加 `role`；`EV_THREAD` 的 blob 带它，UI 的 `ui_thread.role`。新会话：草稿的选择里有 `"role"` 时，core 用这个角色的 agent，起始选项（模型、强度、速度）垫在草稿自己的选择下面（`yc_role_want`）。换人：`CMD_SET_AGENT` 的 agent 可以是 `role:<id>`；没说过话的会话直接换，说过话的照 G20 在下一条消息时换；续接身份变成“续接身份 + `#` + 角色”（没有角色时和原来一样，以前停放的会话还认得），同一个档案换角色就是换一个会话（J3）。
- **背景交给 agent**（J2）：Claude Code 用 `--append-system-prompt-file <数据目录>/run/role-<线程>.md`（0600，每次启动重写，续接时用的也是新的；和 MCP 的配置文件一样在 loop 上写，最多 16 KB）；Codex 是 `thread/start` 和 `thread/resume` 的 `developerInstructions`；ACP 没有系统提示，新会话（`session/new`）的第一条消息前面加 `[ycode role: 名字]\n背景\n[/ycode role]\n\n`。
- **界面**：设置的“角色”页（`views/roles.c`）：每个角色一行（agent 的名字、编辑、删除）、“添加角色…”打开对话框（名字、agent、模型、强度、最多允许、背景、擅长、四个开关）；下面一节“作为角色的 agent”，每个 agent 一个擅长的输入框（离开或回车时存）和“别人可以把活派给它”。**和设计的不同**：agent 的擅长和开关放在角色页而不是 Agent 页，两样东西在一处。输入框的 agent 选择块（草稿和说过话的会话的切换菜单）在 agent 下面列出角色，选了角色时块上显示角色的名字。
- 自测 ROLES（截图 `roles`）：存一个跑在 mock 上的角色，以它开一个会话：会话的 `role` 是它，mock 收到的第一条消息前面是背景。mock_acp 选回答方式前先去掉这段。单元测试 `test_roles`。

- **模式上限**（J1）：`CMD_SET_CONFIG` 设一个 id 里带 “mode” 的选项时，按 `yc_mode_rank`（从 `mcp.c` 挪成公用的）比较，高于这个会话角色的 `mode` 就拒绝并提示（`core-role-mode-ceiling`），草稿选的模式高于上限时换成上限。两边有一个名字不认识时不拦（没法比）。
- **谁说的**（J5）：每条用户消息的条目记下这一轮问的是谁（`title` 是 `role:<id>` 或 `agent:<id>`；G41 的报告仍是 `report`）。一个会话里出现过不止一个（只算已加载的条目，条目数变了才重数，`ui_thread.speakers`）时，用户消息下面一个不可点的小块“X 回答”，带厂商标志。换人时的说明用角色的名字（“从 Reviewer 换到 Mock agent”）。
- 自测 ROLES 还断言了上限（mock 的 “auto” 高于角色的 “ask”，被拒）和换回 agent 后的两段标注（截图 `roles-chat`）。

### 还没做（第 1 步里的）

- 会话列表里用角色的头像；头像和颜色的选择；模型 / 强度从 agent 报告过的选项里选（现在是输入框）和“不可用”的标记。
- 真实 agent 上验证：Claude 的 `--append-system-prompt-file`（帮助里它只出现在 `--bare` 的说明中）和续接时的行为、Codex 续接时换 `developerInstructions`。要用额度，先问用户。
