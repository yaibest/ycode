# 审阅、会话管理、输入框和历史

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 审阅和会话管理

- **审阅和会话管理**（`research/ycode-竞品差距与借鉴.html` 第 5、6 节，2026-11-27）：diff 标签里选中一处改动，工具栏“批注”写下意见（`views/annotate.c`，按线程或按文件夹的工作区存在 UI，最多 `UI_NOTES`），diff 上方列出批注（点一条回到那一处），“发送给 agent”把它们拼成一条消息（文件:行号、代码、批注）发给 diff 所属的会话（工作区的发给 `ui_thread_on_root`），运行中就排队。提交卡片“用 AI 写”（`CMD_GIT_MESSAGE`：core 在 NET 车道取要提交的 diff（暂存区的，否则工作区的，加上未跟踪的新文件开头），截到 24 KB，交给 Claude Code 的 `-p --model haiku --effort low`，没有 Claude 就用 `codex exec -`；测试用 `YCODE_TEXT_CMD`；命令行在 core 的 loop 上算好再交给线程池），结果填进提交框，不自动提交；更多菜单“创建 PR…”（`CMD_GIT_PR`：`gh pr create --fill --web`，在浏览器里确认）；提交失败（钩子、冲突）时卡片下方显示 git 的话和“交给 agent 修”（发给这个文件夹的会话：修好但不提交、不绕过钩子）。会话列表顶部有搜索（标题、项目名，归档的也算），“等你”之后是“置顶”，项目组里不放置顶、归档、稍后处理的，后两者在底部各一组；右键和 ⋯ 菜单：标为未读 / 已读（2026-12-25，见 `docs/ui.md`“待验收”）、置顶、1 小时后 / 明天上午再提醒、归档（`CMD_THREAD_MARK`、`EV_MARKS`，core 在稍后的时间到了时清掉），做完 5 秒内列表顶部可以“撤销”。“回到这里”的确认框多了“保留文件”（`CMD_REVERT` 的 seq 为 1：只回退对话），回退后那条消息（连附件）回到输入框（`ui_revert`）。

## 输入框和历史

- **输入框和历史**（第三批，2026-11-27；跨会话 2026-12-10）：输入框为空（或正是调出的那条）时 ↑ / ↓ 前后翻发过的消息（CUI 的 `CUI_COMPOSER_PREV` / `_NEXT`、`.caret_end`），像 agent 的命令行那样跨会话：先是这个会话的（正文在内存里的，即视图附近的页，最多 `HIST_OWN` 200 条），接着是这个项目其他会话的（新会话的草稿里直接就是它们）。后者是资源 `RK_PROMPTS`（键是项目 id，DB 车道，`state.c` 的 `yc_res_prompts` / `store.c` 的 `yc_store_prompts`）：项目的会话按最后更新时间、每个会话里从后往前取 `IT_USER` / `IT_STEER`（不含子 agent 的会话、ycode 自己发的汇报和别的会话发来的话），最多看 200 个会话；每条一个记录 `线程 \t 正文 \x1e`，同样的正文只留一次（FNV 哈希），超过 `YC_PROMPT_BYTES` 16 KB 的不收，最多 `YC_PROMPTS_MAX` 300 条；`yc_item_save` 存下人的消息时让这个键重算。输入框每帧以 `YC_PRIO_BACKGROUND` 订阅它，按 ↑ / ↓ 时才把两段拼成列表（`composer.c` 的 `hist_list`，按正文去重，指针只在这次按键里用）；调出的是哪条靠正文重新找（`ui_thread.hist_at` 只是提示和“这是调出的”的标记），列表在两次按键之间变了也不会错位；改过的文字不再算调出的，↑ 交回给光标。自测 `COMPOSE` 另在一个新草稿里按 ↑ / ↓ 验证跨会话。对话里选中文字、松开鼠标后，选区末尾的下方浮出“引用到输入框”（按下后在输入框的附件条里加一个引用块，不再往正文里塞 `>` 行，见下面“引用块”）（`chat.c` 的 `quote_bar`，kit 弹层，锚在 CUI `cui_selectable_where` 给的最后一行上；拖动中不出，选区末尾滚出对话区就收起）。按下按钮时 CUI 会清掉选区（弹层在 selectable 外面），所以文字先存下来，指针在上一帧按钮的矩形里或按着没松时一直保留；以前按钮放在输入框上方，按下那一帧就被清掉，点了没反应。自测 `COMPOSE` 真的拖一段选区再点按钮。对话里能选中的：markdown 的各种块，表格、代码块（`codeblock.c` 的画布经 `cui_selectable_lines` 给出各行，自己画条带）、引用、列表、气泡里的文字；从表格或代码块里开始拖也行。自测 `MDSELECT`：mock 的 “rich markdown” 回复含所有块，从头拖到尾逐项检查复制的文字，再从表格、代码块里各拖一次（坐标按回复底部算，mock 回复改了要跟着改）；⌘S 把草稿暂存（`composer.c` 的 `stash`，按线程或草稿的项目，本次运行内，最多 16 条），底部一行的“暂存 N ▾”拿回来；粘贴 `YC_PASTE_ATTACH`（8 KiB，草稿只有 16 KB）以上的文字不进消息，交给 core 存成数据目录 `attachments/pasted-*.txt` 作为附件（`CMD_ATTACH_IMAGE` 的 i1 为 1）；粘贴的图片在附件块上有缩略图（`look/thumbs.c`：粘贴时用 Wuffs 解码，从中间裁成方形、缩到 64 像素，按路径缓存 32 张，CUI 的 `cui_composer_opts.attachment_images`；拖进来的文件不读，仍是文件图标）；点附件块（不是它的 ×）弹出对话框看图片（CUI 的 `cui_composer_opts.opened` / `CUI_COMPOSER_OPEN`，`composer.c` 的 `picture_dialog`；图片由 core 读、解码，资源 `RK_ATTACHIMAGE`，按附件的绝对路径，和 `RK_IMAGE` 同一个解码，最长边 2048；宽随窗口、最多 1000，高不超过窗口的 62 %，能缩放拖动；只认图片扩展名，别的附件点了不响应；自测 `PASTE` 真的点一次）；设置“对话里的工具调用”（`PREF_TOOL_DENSITY`：全部 / 失败的 / 不显示，后者连思考也不显示，正在运行的和子 agent 总显示；`chat.c` 的 `gone_by_density`，按索引判断，不用取正文）。

## 全文搜索（F3，2026-11-30）

- **索引**：schema 17 加一张 FTS5 表 `items_fts(text)`（`content=''`、`contentless_delete=1`、`tokenize='trigram'`，任何文字都能搜，中文不用分词），只收用户消息、回答和子 agent 的消息（kind 1、2、10），工具的输入输出不收。三个触发器随 `items` 的增、删、改更新它（`INSERT OR REPLACE` 是先删后插，所以打开连接时设 `PRAGMA recursive_triggers=ON`，旧的词才会被删掉）。SQLite 编译时打开 `SQLITE_ENABLE_FTS5`。
- **老条目补索引**：迁移时把当时 `items` 最大的 rowid 记进 `ui_state` 的 `fts-backfill-to`，core 每 200 ms 在 loop 上补 100 行（`yc_store_fts_backfill`，进度在 `fts-backfill`），补完停表。之前的条目补完前搜不到，之后写的随触发器立即可搜。`tests/inflate_history.py` 往库里塞条目时先摘掉触发器（Python 自带的 SQLite 可能不认 `contentless_delete`），塞完装回、把补索引的终点推到最后一行。
- **查询**：资源 `RK_THREADSEARCH`（DB 车道，不随文件变化重算），`path` 是查询（至少 3 个字节：一个汉字或三个字母；整句当一个短语，引号和 FTS 的关键字不起作用），`id` 是线程或 0。每行 `线程 \t seq \t 摘要`：摘要是第一处命中前 40、后 80 字节，按 UTF-8 边界截，换行和 tab 换成空格。所有会话的按相关度取 60 条、每个会话最多 3 条；一个会话内的按 seq 取最多 500 条。
- **短词**（2026-12-25，第 29 批）：不到 3 个字符的词不在 trigram 索引里，以前“部署”这样的两个字一直搜不到。现在（`core/storesearch.c`）没有更长的词时，在最近写下的 5000 条里直接比对，新的在前；和长词一起搜时，在长词找到的里面比对。更早的只含短词的消息找不到，窗口里不提示，bot 的工具会写明。整次查询截止 5 秒（`sqlite3_progress_handler`），到时间留下已经找到的。
- **会话列表**：搜索框里的字有 3 个字节以上时，标题命中的下面多一组“对话里的内容”，一行是会话标题加摘要（悬停看全文），点了选中会话并用 `reveal_seq` 滚到那一条（走已有的“滚到某条”通路，不把条目全读进来）。
- **对话页 ⌘F**（编辑器没有焦点时）：对话顶上一条查找栏，显示“第几个 / 共几个”、上一个、下一个（回车也是下一个）、Esc 或 ✕ 关上。每次换到一个命中就 reveal 那一条（展开它所在的工具组、闪一下底色）。页内不再逐字高亮；最近不到一秒、还没落盘的条目搜不到。
- 自测 SEARCHWORDS：只在老会话正文里（不在标题里）的一句话，会话列表搜得到、点开到那一条，对话里 ⌘F 再搜得到；单元测试 `test_store` 测补索引前后、改写后旧词消失、短词（范围、和长词一起、5000 条以外、超时）、工具条目不收。

## diff 批注：保存、行内、已解决（F8，2026-12-01）

- 批注随窗口的会话状态保存（`session.c` 的 `notes`，会话的按线程 id，工作区的按文件夹路径；读回时线程或项目不在了的丢掉），重启后还在。
- diff 里每条批注显示在它那段的最后一行下面：CUI 的 `cui_diff_opts.notes`（见 docs/cui.md），一行同高、着色、只显示第一行文字，所在的未改动段不折叠。
- “发送给 agent”只发还没发过的，发过的留着、标“已发送”，记下发往的会话和当时的轮数；那个会话之后有一轮结束了（且没在运行）时，这一行出现“已解决”的勾，勾上就去掉。“清除”和 × 照旧直接去掉。
- 自测 NOTES 改成：发送后批注还在且标为已发送，这一轮结束后可以勾已解决，勾了就没有了；截图 `notes` 里能看到行内的批注。CUI 的 `cui_tests` 加了批注行的检查（位置、下标、不折叠）。

## 导出对话（F9，2026-12-01）

- 命令面板“把对话导出为 Markdown”：系统的保存对话框（默认文件名取标题，去掉路径字符），`CMD_EXPORT_THREAD`（会话、绝对路径）；条目不在内存时先读入（`yc_thread_defer`），`yc_thread_markdown`（`handoff.c`）整篇拼成 Markdown：标题、agent、每条“你”和“Agent”的话、工具调用的标题和输出（围栏比输出里最长的反引号串多一个），思考、计划、权限、压缩不写；IO 车道先写临时文件再改名，提示里说写到了哪里。工具输出是内存里的（超过 5 KB 的只留头尾）。自测 EXPORT。

## 发送前缩小过大的图片（F12，2026-12-01）

- 消息里的图片在发出前（`encode_work`，IO 车道）检查：长边超过 1568 像素或文件超过 3.75 MB（Anthropic 的接口超过 8000 像素或 5 MB 就拒收，超过 1568 会自己缩）的，解码、按比例缩到长边 1568、用 `media/pngwrite.c`（stb_image_write，公有领域，CUI 带的那份，函数在这里是 static）编成 PNG，写到粘贴图片的目录（`<数据目录>/attach/shrunk-<原文件哈希>.png`，和粘贴的一起 30 天后清掉），消息里的路径换成它；三个驱动照常按路径和扩展名发（Codex 发路径，Claude 和 ACP 发 base64）。对话里显示的还是原来的附件。单元测试：PNG 编码后解码回来一样。自测 IMGSHRINK：3000×2000 的图发出去的是 1568×1045 的 PNG。
- 这一项里 Claude 子 agent 的流式文字、fast 模式、Codex 的 plan 模式和 `/review` 跟着各 CLI 的协议走，这次没做。

- **输入框里的图片和引用**（2026-12-03，调研见 `research/ycode-输入框图片与引用调研.html`，照 Claude Code、Codex CLI 的做法）：
  - **图片占位**：粘贴、拖入、选择的图片得到一个编号，在光标处插入占位 `[图片 N]` / `[Image N]`（`composer-image-token`，按当时的界面语言，存在 `ui_thread.attach_tok` 里，之后切语言也认得）。占位在 CUI 输入框里是一整块（`cui_input_opts.atoms` / `cui_composer_opts.atoms`：退格、删除一次删掉整个，光标跨过它，选区切到它就扩到整个；插入用 `cui_composer_opts.insert`，两边没空格就补）。正文改动（`CUI_COMPOSER_CHANGED`）后占位不见了的图片自动去掉（`drop_untold`）；附件块上点 × 连正文里的占位一起去掉。附件块显示占位的名字（“Image 1”），悬停看文件名。编号在这个线程里本次运行内递增、不复用（`attach_next`，第一次时从已载入的消息里接着数），之前消息里的 [图片 1] 不会和新的混。
  - **发出**：文件 JSON 里图片是 `{"path", "label"}`（别的文件仍是字符串；`core/state.c` 的 `yc_files_parse` 两种都认，标签最长 64 字节）。三个驱动在每张有标签的图片前加一个文字块写着标签，图片在前、正文在后（Anthropic 视觉文档的建议；没有标签的照旧先正文后图片）：Claude 是 `text` + `image` 块，Codex 是 `text` + `localImage` 输入，ACP 是 `text` + `image`（不支持图片时是 `resource_link`）。mock ACP 把收到的块顺序写进数据目录的 `mock-acp-blocks.txt`，自测 `PASTE` 检查。
  - **对话里**：用户消息下面的图片是卡片（64 的缩略图，`cover` 取中间一块，下面写占位的名字“Image 1”；core 解码 `RK_ATTACHIMAGE`，最长边 160），悬停描边、提示文件名，点了弹出看图（`ui_show_picture`，对话框每帧只建一次 `ui_picture_dialog`）；别的文件仍是小标签。正文里的占位画成行内的缩略图加名字的底色块：有占位的消息改用 markdown 画（`user_text_rich`：用户原文的 ASCII 标点全部转义、行尾变硬换行、行首空格换成不换行空格，占位换成 `![▢](yc-pic:N)` 加行内代码；缩略图高 18、保持比例、最宽 48，没解码好时显示 ▢）；没有占位的消息照旧是纯文字。
  - **引用块**：“引用到输入框”在附件条最前面加一块：消息图标 + “第 N 轮：首行……”（`composer-quote-chip`，首行最多 40 字节），悬停看全文（`cui_composer_opts.attachment_tips`），点它回到原文（`reveal_seq`），× 去掉；最多 8 段（`QUOTES_MAX`），每段 4000 字节。来源是选区开头所在的条目：`items()` 每帧记下上一帧建出的条目在屏幕上的位置（`laid_out`，最多 256 条），按选区第一行的位置找。发出时 `ui_composer_outgoing` 把每段写成“引用第 N 轮：”一行加 `> ` 行，空一行，再接正文；⌘S 暂存带着附件、占位和引用一起走。对话里这样开头的用户消息把每段引用画成卡片（`quote_card`）：左边一道强调色的竖线，标题（“引用第 N 轮”，去掉冒号），前 2 行，多的放在“展开 / 收起”里（160 ms 的折叠），右上角的按钮跳到那一轮的回复（`turn_reply_seq`：第 N 条用户消息后面的第一条）；`quoted_len` 只认“冒号结尾的一行 + `> ` 行”。

## 回复翻译（2026-12-09）

（2026-12-12）翻译用的 agent 也可以是直连的端点（设置里“直连（不启动 CLI）”一组，值是 `api:<id>`；没有思考层级那一行）。见 `docs/agents.md` 的“直连模型 API”。

设计在 `docs/design/agent/translation.md`。每条结束了的回复（`IT_TEXT`）的复制、点赞后面多一个“翻译”按钮（`views/translate.c` 的 `ui_reply_actions`，代替原来的 `kit_copy_action`；按钮由 `kit_reply_actions` 画：CUI 的 `cui_response_actions` 后面接一个地球图标，翻译中换成方块、点亮，出错是红色）。

- **状态**：没翻译 → 点了开始、展开；翻译中 → 点了停止，收到的丢掉；已翻译 → 点了展开或收起；出错 → 点了重试。展开或收起是窗口的状态（`UI_TR_KEYS` 256 条，按最近使用淘汰）。
- **数据**：`CMD_TRANSLATE`（thread、seq 是条目、s1 语言、i1 开始或停止）；`RK_TRANSLATION`（线程、seq、语言）是一条的 JSON `{state, text, error, cut, agent, model}`：跑着的、刚完成的、失败的在内存（`agent/translate.c`，最多 64 条，`now` 提供），否则 DB 车道读表；流式的增量最多每 33 ms 出一个新版本。`RK_TRANSLATIONS`（线程、语言）列出有译文的 seq，按钮的“已翻译”靠它，没展开的行不逐条订阅。
- **原文**：线程在内存时取内存里的（表可能慢一秒），否则 DB 车道读；只翻 `IT_TEXT`；超过 32 KB 只译前面（按字符截断，译文末尾说明）。提示词把原文放在 `<text>` 里并写明里面不是指令。
- **存储**：schema 34 的 `translations(thread_id, seq, lang, src_hash, text, cut, agent, model, at)`，不进 `items`；`src_hash` 是原文的 FNV-1a，原文变了旧译文不显示。删线程靠外键级联；回退删掉的条目，它们的译文一起删（`yc_translate_items_gone`）。换目标语言后这一条是“没翻译”，旧语言的还在表里。
- **译文区**：`kit_fold_progress` 开合；左边一条强调色细线，顶上“译文 · 语言 · 模型”和复制；`cui_markdown` 流式渲染；第一个字之前是骨架；出错是 `kit_alert` 加“重试”。
- **设置**（设置 › Agent › CLI 页顶上的“翻译”组，`PREF_TEXT_TR_*`，键 `translation.agent/.model/.effort/.language`，core 读前三个）：agent（自动，或 Claude、Codex 系的 agent 和档案，不可用的列出但不能选）、模型（`RK_AGENTOPTS` 的模型，默认最便宜）、思考层级（随模型，默认最低）、译成（默认跟界面语言）。换 agent 时模型和层级回到默认。
- **自测** `TRANSLATE`（`tests/run.sh` 登记）：mock Claude 的回复由 mock Claude 翻译（`mock_claude.py` 的 `YCODE_TEXT_RUN` 分支，记下参数和目录）；流式、收起再展开不再起任务、参数检查、慢的中途停止、失败的提示，截图 `translate-open`、`translate-error`、`settings-translation`；`=2` 重启后已翻译、展开不起新任务。`YCODE_TEST_TR_AGENT`、`YCODE_TEST_TR_LANG` 换成真实 agent（见 `docs/testing.md`）。

## 划词翻译（2026-12-13）

设计在 `docs/design/agent/translation-select.md`。在对话、编辑器、终端里选中一段文字，就地弹出流式的译文；不进对话、不进文件、不落库。agent、模型、思考层级、目标语言都用回复翻译那一组设置。

- **入口**：对话里选中后浮出的那一条，“引用到输入框”后面多一个“翻译”（`chat.c` 的 `quote_bar`；按钮的矩形 `quote_btn` 盖住两个按钮，指针在上面时选区的文字一直留着）。编辑器右键菜单的“翻译选中内容”（在“问 agent”后面），终端右键菜单的同名项（在“粘贴”后面）。快捷键 ⇧⌘Y（其他平台 Ctrl+Shift+Y，`UI_K_TRANSLATE_SEL`，`SCOPE_VIEW`）：对话里在浮条出现时有效；编辑器在它的按键表里（`ED_KEYS`）；终端在把按键交给 shell 之前先认它（有选区时）。没有选区时菜单项置灰。
- **锚点**：对话里是选区末尾；编辑器是上一帧画光标的位置（`caret_seen`）；终端是指针的位置（限在终端里面）。
- **弹层**（`views/seltr.c`）：kit 弹层，宽度取窗口减 32，限在 320–560；顶上“译文 · 语言 · 模型”、复制、关闭；译文放在滚动区里，高度跟内容走，最多 300 和窗口高度的 40 % 里较小的那个；第一个字之前是骨架（从第一帧起）；出错是 `kit_alert` 加“重试”；底下一行写发到了哪里（“已发给 Mock Claude”，直连的带主机）。同一时刻只有一个，开新的就把旧的关掉。点外面、按 Esc、点关闭都会关掉；还在跑的就发 `CMD_TRANSLATE_TEXT` 的 STOP。**弹层在下一帧才打开**（`to_open`）：在对话的浮条（另一个弹层）里点按钮时当场打开，它会算作那个弹层的子弹层，跟着一起关掉。
- **第一次发给直连的第三方**：翻译 agent 是 `api:<id>` 且不等于 `translation.selectionAllowed`（`PREF_TEXT_TR_SEL_OK`，没有设置行）时，弹层先问一次，写明发给谁、哪个主机，提醒编辑器和终端里可能有密钥；点“翻译”记下这个端点。用 CLI 时不问。
- **数据**：`CMD_TRANSLATE_TEXT`（s1 语言，s2 原文，i1 开始或停止，i2 为 1 表示客户端已截断；停止时 s3 是键的 path）。键的 path 两边各自算（`proto/msg.c` 的 `yc_seltr_path`：`语言:原文截到 8 KB 后的 FNV-1a 64 位`），所以不需要请求号和回复事件。`RK_TEXT_TRANSLATION` 只在内存（IO 车道，`now` 提供），JSON 和 `RK_TRANSLATION` 同形；不认识的键回 `{"state":"none"}`。
- **core**（`agent/seltr.c`）：最多 32 条（`YC_SELTR_CACHE`），做完的译文合计 256 KB（`YC_SELTR_CACHE_BYTES`），超了按最近使用淘汰做完的；同时跑 4 个（`YC_SELTR_RUNNING`），多了这一条直接失败（“翻译忙”）。同一段再要一次直接用缓存（计数 `reused`）。译文上限 32 KB（`YC_SELTR_OUT`）。文本任务带 `urgent`，排在回复翻译这类不急的前面（`textjob.c`：插到第一个不急的前面）。系统提示在回复翻译的后面加一句：可能只是半句话、日志或代码，照原样翻，不补全、不解释，全是代码就原样返回。
- **计数**：`RK_STATS` 多两行：`seltr`（开始、完成、失败、取消、命中缓存、拒绝、淘汰、条数、字节）和 `textjob`（开始、完成、失败、取消、拒绝、在跑、其中直连、排队、排队最多）。
- **自测** `SELTRANSLATE`（`tests/run.sh` 登记）：真的拖出选区、点浮条上的“翻译”，等到译文（截图 `seltr-open`）；关掉后同一段再翻，任务数不变（缓存）；`MOCK-SLOW` 中途关掉（core 的取消计数）；`MOCK-FAIL` 的提示（截图 `seltr-error`）；最后核对 `RK_STATS` 的 `seltr` 那一行。单元测试 `test_textjob` 里核对 `yc_seltr_path`（同一段同一个键、换语言换键、截断落在字符边界上）。编辑器和终端的入口只看了菜单截图，自测没有走到。

## 发送前翻译（2026-12-10）

设计在 `docs/design/agent/translation-send.md`。打开“设置 › Agent › CLI › 翻译”里的“发送前翻译我的消息”（`translation.send`，`PREF_TRANSLATE_SEND`）以后，你发的消息先译成“发送时译成”的语言（`translation.sendLanguage`，`PREF_TEXT_TR_SEND_LANG`，空 = English）再给 agent；条目里原文和译文都在。翻译用的 agent、模型、思考层级和回复翻译共用。

- **发送链路**（`core.c`）：`cmd_prompt` 只记下消息（条目、标题、turn、`TH_STARTING`），然后要么开翻译任务（`yc_sendtr_start`），要么直接 `prompt_send`。`prompt_send` 把 agent 该收到的文字包上交接、点名、续跑提示后 `turn_go`；交接只取这条消息之前的条目。翻完由 `agent/sendtr.c` 调 `yc_prompt_send`。插话（`steer`）同样先建 `IT_STEER` 条目再翻，翻完 `yc_steer_item`；这一轮已经结束或驱动不接受时标 `TS_SKIPPED`，原文排到队首。
- **翻哪些**（`yc_sendtr_wanted`）：开关开着、`msg_from == YC_FROM_OWNER`、不是报告、不带卡片、不是续跑、不是“/”命令、不是子 agent 的线程，而且 `yc_send_needs_translation`（`textparse.c`，纯函数）认为不是目标语言：去掉代码块、行内代码、URL、`@` 提及后数字母；拉丁目标遇到别的文字就翻，中日韩俄目标看本书写系统的字母是否到 30%，其他语言一律翻，一个字母也没有就不翻。
- **状态**在条目的 `detail` 里：`{"send": {state, lang, text, agent, model, error}}`（`proto/msg.h` 的 `YC_SEND_*`：waiting、running、done、failed、original）。流式增量最多每 33 ms 推一次条目（`YC_SENDTR_FLUSH_MS`）。同时在翻的最多 `YC_SENDTR_MAX` = 32 条，满了这条直接失败。原文超过 32 KB、译文被截断、译文为空都算失败，绝不发半截。
- **失败以后**：线程回到空闲，消息没发出去。`CMD_TRANSLATE` 的 i1 `YC_TRANSLATE_SEND_RETRY` 再翻、`YC_TRANSLATE_SEND_ORIGINAL` 发原文（state 变成 original）；只对线程里最后一条 `IT_USER`、没有在跑时有效；线程没在内存时先读进来。失败的那条还在时又发的消息进队列并暂停（`sendtr_hold`，toast `core-send-tr-held`），`queue_start` 也不往下走；那条发出去时 `yc_queue_release` 放开队列，这一轮结束后照常继续。停止（`cmd_cancel`）取消翻译任务，那条变成失败（`core-send-tr-stopped`）。
- **重启**：读进条目时（`state.c` 的 `install`），waiting / running 而又不在翻的，改成失败（`core-send-tr-interrupted`），重试和发原文照常可用（从条目本身取原文和附件）。线程没读进内存时，数据库直接提供的分页里还是旧状态；这样的条目总是线程里最后一条用户消息，打开线程时就会读进内存，所以实际看不到。
- **交接**：`handoff.c` 的 `render` 对 done 的 `IT_USER` / `IT_STEER` 用译文。
- **界面**（`views/translate.c` 的 `ui_sent_translation`，`chat.c` 在用户消息和插话下面调用）：右对齐的一行状态（“正在译为 English…”、可点的“已译为 English 发出”、“没有翻译，已发送原文”），下面是 `kit_fold_progress` 开合的译文区：左边细线、“发给 agent 的译文 · 语言 · 模型”、复制；流式 markdown，第一个字之前出骨架；失败时 `kit_alert` 加“重试”“发送原文”。翻译中和失败的那条展开，翻完保持展开直到收起（`UI_TR_KEYS` 表，和回复翻译共用）；其余默认收起。`detail` 按（线程、seq、版本）解析一次，留 8 个槽。翻译期间标题栏状态写“翻译中”（`ui_sent_translating`，只看打开着的线程的最后一条消息），对话底部不再出“正在启动 agent”。输入框底栏在开关打开时有“→ EN”（点了打开设置）。
- **自测** `TRANSLATE_SEND`（`tests/run.sh` 登记）：mock Claude 兼做翻译（`[en] ` 加原文）；流式后 agent 收到译文（读 `mock-claude-prompt.txt`）；英文不翻；慢的停止 → 失败，这时发的消息被暂停在队列里；重试后两条按顺序发出；`MOCK-FAIL` 的失败后发原文；`steady` 一轮里插话先翻再插；截图 `send-done-open`、`send-translating`、`send-failed`、`settings-send-translation`。单元测试在 `test_textjob.c`，fuzz 并进 `fuzz_textjob`。
- **还没做**：重启收尾没有自测（只有单元覆盖的读写）；会话列表的摘要没有“翻译中”（列表里照旧是“运行中”）；真实 agent 还没跑过这条路径。

