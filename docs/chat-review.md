# 审阅、会话管理、输入框和历史

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 审阅和会话管理

- **审阅和会话管理**（`research/ycode-竞品差距与借鉴.html` 第 5、6 节，2026-11-27）：diff 标签里选中一处改动，工具栏“批注”写下意见（`views/annotate.c`，按线程或按文件夹的工作区存在 UI，最多 `UI_NOTES`），diff 上方列出批注（点一条回到那一处），“发送给 agent”把它们拼成一条消息（文件:行号、代码、批注）发给 diff 所属的会话（工作区的发给 `ui_thread_on_root`），运行中就排队。提交卡片“用 AI 写”（`CMD_GIT_MESSAGE`：core 在 NET 车道取要提交的 diff（暂存区的，否则工作区的，加上未跟踪的新文件开头），截到 24 KB，交给 Claude Code 的 `-p --model haiku --effort low`，没有 Claude 就用 `codex exec -`；测试用 `YCODE_TEXT_CMD`；命令行在 core 的 loop 上算好再交给线程池），结果填进提交框，不自动提交；更多菜单“创建 PR…”（`CMD_GIT_PR`：`gh pr create --fill --web`，在浏览器里确认）；提交失败（钩子、冲突）时卡片下方显示 git 的话和“交给 agent 修”（发给这个文件夹的会话：修好但不提交、不绕过钩子）。会话列表顶部有搜索（标题、项目名，归档的也算），“等你”之后是“置顶”，项目组里不放置顶、归档、稍后处理的，后两者在底部各一组；右键和 ⋯ 菜单：置顶、1 小时后 / 明天上午再提醒、归档（`CMD_THREAD_MARK`、`EV_MARKS`，core 在稍后的时间到了时清掉），做完 5 秒内列表顶部可以“撤销”。“回到这里”的确认框多了“保留文件”（`CMD_REVERT` 的 seq 为 1：只回退对话），回退后那条消息（连附件）回到输入框（`ui_revert`）。

## 输入框和历史

- **输入框和历史**（第三批，2026-11-27）：输入框为空（或正是调出的那条）时 ↑ / ↓ 在这个会话的消息里前后翻（CUI 的 `CUI_COMPOSER_PREV` / `_NEXT`、`.caret_end`；只翻正文在内存里的，即视图附近的页）；对话里选中文字时输入框上方出现“引用到输入框”（`chat.c` 的 `quote_bar`，按下按钮会清掉选区，所以先把文字存下来）；⌘S 把草稿暂存（`composer.c` 的 `stash`，按线程或草稿的项目，本次运行内，最多 16 条），底部一行的“暂存 N ▾”拿回来；粘贴 `YC_PASTE_ATTACH`（8 KiB，草稿只有 16 KB）以上的文字不进消息，交给 core 存成数据目录 `attachments/pasted-*.txt` 作为附件（`CMD_ATTACH_IMAGE` 的 i1 为 1）；粘贴的图片在附件块上有缩略图（`look/thumbs.c`：粘贴时用 Wuffs 解码，从中间裁成方形、缩到 64 像素，按路径缓存 32 张，CUI 的 `cui_composer_opts.attachment_images`；拖进来的文件不读，仍是文件图标）；设置“对话里的工具调用”（`PREF_TOOL_DENSITY`：全部 / 失败的 / 不显示，后者连思考也不显示，正在运行的和子 agent 总显示；`chat.c` 的 `gone_by_density`，按索引判断，不用取正文）。
