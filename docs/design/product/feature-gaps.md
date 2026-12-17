# 其余功能缺口（F3–F14）

[设计总览](../README.md) · 计划：[第 5 批](../../plans/05-editor-lint-search.md)（F3）、[第 7 批](../../plans/07-features-platform.md)（其余）

F1（诊断）见 [`editor/lint.md`](../editor/lint.md)，F2（工作树）见 [`worktree/`](../worktree/)。

## 功能面现在到哪了

| 部分 | 程度 | 主要缺口 |
|---|---|---|
| Agent 接入（Claude Code、Codex 原生，ACP 通用） | 完整 | ACP 没有 MCP 服务（F6）；后台任务不能停止（F5） |
| 对话页 | 完整 | 不能在对话里搜索（F3）；不能导出（F9） |
| 会话管理、排队、插话、限额续跑、休眠、导入 | 完整 | 全文搜索（F3） |
| 多账号、供应商、窗口内登录 | 完整 | |
| Checkpoint 和回退 | 能用，有隐患 | B1、A11、G8、G28 |
| Git | 提交流程完整 | A1；没有 log、冲突解决界面（F7） |
| 编辑器 | 查看和轻量编辑完整 | 没有诊断（F1） |
| 终端 | 完整（macOS） | |
| 预览 | Markdown、Mermaid、图片、JSON | 行内图片和网络图片（F10）；CSV（F14） |
| 设置和界面语言 | 完整 | 快捷键不能改（F4） |
| 文字 | 中日韩完整 | 需要整形的文字（F13） |
| 桌面集成 | 偏少 | 菜单栏、自动更新（L7） |
| Windows、Linux | 没有实际运行过 | [`platform.md`](platform.md) |

## 条目

按“使用者最先碰到”排，不是按工作量。

| 编号 | 缺口 | 做法 | 级 | 量 |
|---|---|---|---|---|
| F3（已做 11-30，见 docs/chat-review.md；页内不逐字高亮） | 对话里不能搜索；会话搜索只匹配标题和项目名 | SQLite 的 FTS5（amalgamation 里有，编译时打开）：items 的文字建一张外部内容的 FTS 表，随条目落盘更新。会话列表的搜索框多一组“内容里的命中”（资源 `RK_THREADSEARCH`，DB 或 IO 车道）；对话页 ⌘F 用同一张表定位到条目，再在页里高亮 | P1 | 中 |
| F4（已做 12-01，见 docs/ui.md） | 快捷键不能改 | `keys.c` 的表已经是唯一来源：加一层覆盖（设置里存“命令 id → 键”），设置页的只读列表每行加“录制”，冲突时标出两条。**主要工作量**：按键的处理处要统一从表里查（现在是“按键本身仍在起作用的地方处理”） | P2 | 中 |
| F5（已做 12-01；Claude 的停止 12-02 补上：`stop_task`，见 docs/subagents.md） | 后台任务不能停止、看不到输出 | Codex：打开实验性 API 用 `backgroundTerminals/terminate`。Claude：没有控制请求，先只做“看输出”（任务的 `output_file`，经 core 读成资源），停止等 CLI 提供 | P2 | 中 |
| F6（已做 12-01，见 docs/agents-mcp.md） | ACP agent 没接 ycode 的 MCP 服务（`drv_acp.c:162` 发空数组） | `session/new` 的 `mcpServers` 填 HTTP 的那一项（URL 加带令牌的头）；agent 在 `initialize` 里没声明支持 HTTP 的 MCP 时不填 | P2 | 小 |
| F7（已做 12-01；stash 12-02 补上，见 docs/search-git-terminal.md） | Git：没有冲突解决界面、log、stash | 冲突：lint 的冲突标记规则已经能定位每一处；diff 标签对冲突文件显示“用我的 / 用对方的 / 都保留”三个按钮（改文本，不调 git），全部解决后 `git add`。再加“交给 agent 解决”。log：分支卡片里最近 50 条提交的列表（资源），点开看那次提交的改动。stash 不急 | P2 | 中 |
| F8（已做 12-01，见 docs/chat-review.md） | diff 批注只在本次运行内保留，不在行内，没有“已解决” | 批注随会话存档保存（它本来就是 UI 的状态）；在 diff 的对应行下面内联显示；发送给 agent 之后标成已发送，下一轮结束后可以勾“已解决” | P2 | 中 |
| F9（已做 12-01，见 docs/chat-review.md） | 对话不能导出 | 命令面板“导出会话为 Markdown”：用交接文本的那套拼法（`handoff.c`），不截断，经 core 写到用户选的位置 | P3 | 小 |
| F10（网络图片已做 12-01，行内图片 12-02，见 docs/editor.md） | Markdown 里行内图片和网络图片不显示 | 行内图片：CUI 的行内布局要支持固定尺寸的内联块（CUI 的改动，先读 `third_party/cui/CLAUDE.md`）。网络图片：core 在 NET 车道用 `curl` 取，只 https、有大小上限、**默认关**（避免打开文档就对外发请求） | P3 | 中 |
| F11（已做 12-01，用量页 12-02，见 docs/ui.md） | 额度没有接近上限的警示、没有用量页；通知只有一个总开关 | 状态栏额度超过 80% 用警告色；通知拆成三个开关（完成、出错、等你） | P3 | 小 |
| F12（图片缩小已做 12-01，其余跟着 CLI，见 docs/chat-review.md） | 对话页文档里列的：Claude 子 agent 的流式文字、Claude fast 模式、Codex 的 plan 模式和 `/review`、发送前缩小过大的图片 | 图片缩小最实在（`media/image.c` 已有按比例缩小，再加 PNG 编码即可，避免 agent 因图片过大拒收）；其余跟着各 CLI 的协议走 | P3 | 中 |
| F13 | 需要整形的文字（阿拉伯文、希伯来文、泰文、天城文） | **不排期**：等 CUI 的 `CUI_TEXT_SHAPING` 稳定 | P3 | 大 |
| F14（CSV 已做 12-01，见 docs/editor.md） | PDF / Office / CSV 预览 | CSV 可以做成表格视图（纯 C，虚拟化的行）；PDF、Office 继续“用系统应用打开” | P3 | 中 |

## 依赖

- F3 的 ⌘F 高亮和对话页虚拟化有关：定位到条目要走已有的“滚到某条”通路，不能为了搜索把条目全部载入。
- F7 依赖 lint 第 1 步（冲突标记规则）。
- F9 用交接文本第二版（G22）之后的拼法更合适，但不依赖它。

## 明确不做或推后的

已有决定的：LSP、WebView（所以 HTML 回复、PDF 内嵌预览都没有）、远程（第 9 批已做）、手机端（12-17 改为要做，见 [`mobile/mobile.md`](../mobile/mobile.md)）、事件日志 / projection / outbox、预测下一条消息、统一的权限分级。

没开始、也没排期的（竞品差距文档里列着，没有决定）：plan 模式干净停止（拦 `ExitPlanMode`）、`/goal`、对话和原始 CLI 切换、不属于项目的临时会话、@ 另一个会话、把文件拖到会话行上、读屏、语音。要做哪个时先补设计。

“自动化和定时”此前是“暂不做”，现在由 bot 的第 2 步承载（[`bot/bot.md`](../bot/bot.md)），不另做一套。
