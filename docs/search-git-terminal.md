# 搜索、Git 视图、分支、终端、运行配置

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 已做

- 侧栏搜索（`searchview.c`，照 Winc 的面板）：查找框里有展开替换的箭头、Aa / ab / .* 开关和过滤；过滤展开“包含”“排除”（逗号分隔的 glob，`searchmatch.c` 的 `yc_search_path_ok`，`CMD_SEARCH` 的 s3）和“也搜被 git 忽略的文件”；结果按文件分组、计数胶囊、行号，悬停可从列表移除。
- Git 视图（`gitview.c`）：文件夹 / 分支一行；“更改”和“未跟踪的文件”两组，组和文件都有勾选框，只提交勾选的（`CMD_GIT_COMMIT` 的 s2 是路径列表），未跟踪的文件默认不勾选（同 Winc）；文件夹里还有别的 git 仓库时（`core/git/gitrepos.c`，资源 `RK_REPOS`，最多 4 层、32 个），当前仓库的改动放在带“Current”的仓库行下面（浅色底），有改动的其他仓库列出各自的文件（点开文件），没有改动的归在“Repositories without changes”，嵌套仓库不会出现在当前仓库的未跟踪文件里、也不会被提交；提交卡片上方是工作树一组（`git worktree list`：当前的、分支、未提交的改动，或“merged” / 领先几个提交）；悬停换成“打开”和“放弃更改”（`CMD_GIT_DISCARD`，未跟踪的移到废纸篓，先确认）；底部提交卡片有“修改上次提交”和“提交并推送”。改动列表和文件文本都是资源（见“架构约定”），列表变了按路径保持选中的文件；文件树的 git 字母不再每 3 秒轮询，由目录监视推送。
- **文件树里被 git 忽略的置灰**（2026-12-02）：名字用 `text_dim`，图标 45% 不透明（`files.c` 的 `IGNORED_ICON_ALPHA`、`ui_icon_file_faded`）。core 列目录（`RK_DIR`，`fs/files.c` 的 `mark_ignored`）时先跑一次 `git --literal-pathspecs ls-files -z --others --ignored --exclude-standard --directory -- 这一层`（2026-12-04，V5：5 万个文件的仓库根上 49 ms，原来的 check-ignore 两批 155 ms），列出的条目（文件，或带 `/` 的文件夹）置灰，更深处的被忽略文件不让它所在的条目置灰，这一层或它上面的文件夹被列出就整层置灰（`text/gitpath.c` 的 `yc_git_ignored_list`，`test_gitpath`、`fuzz_gitpath`）。和 check-ignore 不同的一处：一个本身不匹配忽略规则、但里面全是被忽略文件的文件夹，ls-files 把它当整个被忽略的列出来，现在也置灰。回答超过 1 MB 时退回原来的做法：对这一层的条目跑 `git -c core.quotePath=false check-ignore -- ./路径...`，每批最多 256 条、参数 64 KB，被忽略的种类字母大写；文件夹本身先问，被忽略就整层都是、不再问。路径前加 `./`，以 `:` 开头的名字不被当成 pathspec 魔法（check-ignore 不支持 `--literal-pathspecs`）；输出按问的顺序逐行对回去，带引号的路径由 `text/gitpath.c` 解开（`test_gitpath`、`fuzz_gitpath`）。已跟踪的文件不算忽略；不是仓库、git 失败或超时就都不标。开销和展开的目录成正比，不遍历被忽略的大目录。只改了 `.gitignore` 时，已经展开的子目录要等它自己变化或点刷新才重新标（目录监视只看那一层）。自测 IGNORED。
- 状态栏的分支（`branches.c`）：点开分支卡片，搜索或新建分支、拉取 / 推送 / 获取、新建工作树，本地 / 远程 / 标签三组（资源 `RK_BRANCHES`；`CMD_GIT_SWITCH`、`CMD_GIT_PULL`、`CMD_GIT_FETCH`）。
- 终端面板（`termpanel.c`）：A 里是内容区下面的独立卡片（侧栏保持全高），C 里是线程页旁边面板的一个标签（同一个组件，`M.panel_term`；显示与否一律走 `ui_term_show` / `ui_term_shown`，⌘J、标题栏、状态栏、启动台都打开面板里的终端，C 不画底部卡片，最大化用面板自己的 ⤢）；上方的缝拖动调高度（至少 96，编辑区留 120），最大化时取代内容区，可隐藏；终端属于 root（项目目录或某个 worktree），不属于线程：同一个 root 的线程共用这些终端，在它们之间切换时终端不动；没有项目或线程再用这个 root 时，core 结束它的 shell（`yc_term_reclaim`），UI 回收面板和模拟器（`ui_term_reclaim`）。每个 root 最多 `YC_TERMS` 个终端，最多 64 个 root 同时开着终端（再多就提示）；`CMD_TERM_*` / `EV_TERM_*` 的 `thread` 字段放的是 root，i3 是终端序号，seq 是 UI 给的代号（旧 shell 的退出不会落到新终端上）；颜色跟随主题（文字、背景、16 个 ANSI 色）。选中和复制（`term.c` 的 `selection_input`，2026-11-29）：用 libghostty-vt 的选区手势（拖动按格、双击按词、三击按行，⌥ 拖出矩形块）和它自己记的选区（跟着内容走，输出滚动时不跑），按住拖出上下边缘时每 50 ms 滚一行，按住时滚滚轮选区跟着延伸；⌘C / ⌘A（其他平台 Ctrl+Shift+C / A，Ctrl+C 留给 shell）、右键菜单的复制 / 粘贴 / 全选；复制用它的 formatter（被折行的合成一行、去掉行尾空白）；打字或粘贴时选区清掉。自测 TERMSELECT（隐藏窗口没有焦点，用 `YCODE_SELFTEST_FOCUS`）。输入法和宽字符（2026-12-05）：光标落在宽字符（中文、emoji）上时盖住它的两格（格子的 `GHOSTTY_CELL_DATA_WIDE`，在后半格上时退回前半格）；输入法组字时（`cui_preedit_text`），组字串画在光标处、盖住底下的格子，按 `ghostty_unicode_codepoint_width` 排列（宽字符两格，超出右边界时整体左移），带下划线和输入法自己的插入点，提交前不发给 shell；有焦点时每帧用 `cui_set_text_input_rect` 把光标（加上组字串里插入点的列数）告诉输入法，候选框跟着光标走。自测 `YCODE_SELFTEST_TERM_IME`（光标宽 2 格、组字串 6 列）。绘制分两遍：先画整个网格所有格子的背景，再画字（2026-12-07）：宽字符从第一格画、占两格，逐格画时第二格的背景（选中、带底色的行）盖掉了它的右半边；下划线和删除线在宽字符上也盖两格。滚轮（2026-12-07，`wheel_to_program`）：程序自己处理滚动时滚轮交给它，和其他终端一样：开了鼠标上报（vim 的 mouse=a、htop、agent 的 TUI）的，用 libghostty-vt 的鼠标编码器在指针处发第 4 / 5 键（按程序要的格式，SGR 等）；没开鼠标上报但在备用屏幕上（less、man）且备用滚动（1007，libghostty-vt 默认开）开着的，发上 / 下方向键（按 DECCKM）；其余情况和按住 Shift 时滚终端自己的历史。触控板不足一行的部分攒着，一帧最多发 `WHEEL_STEPS_MAX`（20）步。原来一律滚历史，备用屏幕没有历史，滚轮就被吞了。点击和拖动还不发给程序（仍是选区）。自测 `YCODE_SELFTEST_TERM_WHEEL`（tty 回显收到的序列）。拆分：一个标签里最多并排 4 个终端，各有一条带名字和关闭按钮的窄条。关掉的终端（`term_forget`）立刻从列表里摘掉，但到下一帧开始时才释放（`term_frame_begin`，`main.c` 每帧调）：CUI 的画布在帧末才画，同一帧前面已经搭好的画布还拿着它的指针（窗格条的 × 和运行确认对话框都在 `term_view` 之后关终端，2026-12-02 曾因此 use-after-free）。自测 TERMRUN 在画布搭好后关掉一个窗格（`unsplit=1`）。尺寸变化时（面板最大化 / 还原、拖窗口或分隔线）终端的网格先不变、裁着画（比画布高时底部对齐，提示符在视野里），新尺寸保持 `RESIZE_SETTLE`（120 ms）后才真正 resize（`term.c`，`ui_term_test_resizes` 计数）：原来每帧 resize，文字每帧重新折行、shell 每帧收到 SIGWINCH 重画提示符，C 的面板最大化一次要 resize 十来次。
- 默认 shell（2026-12-08）：设置的终端页“默认 shell”（`terminal.shell`，文本设置 `PREF_TEXT_TERM_SHELL`）。下拉菜单列出 `RK_SHELLS`（默认的那个写成“系统默认（zsh）”），菜单顶上的输入框可以填别的路径或命令名（回车）。core 在 `yc_term_open` 里读它（`chosen_shell`）：`~` 展开成家目录，命令名在捕获的 PATH 里找；找不到就提示 `core-shell-missing`、改用默认的。只管交互终端：运行配置的命令仍用默认的登录 shell 跑（`-c` 的写法照 sh 的规矩）。`yc_pty_open` 多了 `shell` 参数（NULL 是默认）；POSIX 只给认识的 shell 加 `-l`（sh、bash、zsh、fish、nu、pwsh……，`takes_login`），别的不加参数，免得不认识的参数让它起不来。已经开着的终端不变。终端标签的名字用这个 shell 的文件名（没设时用 `RK_SHELLS` 的第一行）。
- 程序设的标题、响铃和通知（2026-12-08，`term.c` 装 libghostty-vt 的回调）：OSC 0 / 2 的标题（`TITLE_CHANGED`；`RESET` 时清空）存在模拟器上，最多 `TERM_TITLE_MAX` 120 字节，按字符截、控制字符换成空格（`base/util.c` 的 `yc_clean_line`，`fuzz_term` 也走它）；“用程序设的标题”（`terminal.programTitles`，默认开）时标签和拆分窗格的条用它代替“zsh 2”，运行配置的标签仍用配置名；标签名最宽 `TAB_TITLE_W` 200，超出用“…”截断、悬停看全文。响铃（BEL）在没人看着这个终端时（窗口不在前面，或上一帧没画它）在标签上画一个点，终端拿到键盘焦点时消失。OSC 9 / 777 的通知在没人看着时发成系统通知（`ui_notify_terminal`，id `term-<root>-<序号>`，点开时显示终端面板并聚焦它），没有标题时用终端的标题；每个终端 `TERM_NOTE_EVERY` 3 s 最多一条，多的丢掉；标题最多 200 字节、正文 1000 字节。“通知和响铃”（`terminal.notifications`，默认开）关掉时两者都不做。OSC 7（工作目录）还没用上。自测 `YCODE_SELFTEST_TERM_TITLE`（加 `YCODE_SELFTEST_TERM_SHELL=/bin/sh`：选的 shell 跑起来、标题、响铃、通知都到，再截一张设置终端页）。
- 运行配置（`core/term/runconfig.c`，照 Winc）：`.ycode/run.json`（`configurations`：name、command、args、cwd、env，允许注释），没有这个文件时从项目根目录的文件识别（Node、Rust、Go、Python、Zig、CMake、make、just；Winc 还认的其他种类没有做）。标签栏右侧选配置、运行 / 再次运行、停止；每个配置一个标签，再次运行替换它，结束后保留输出。命令来自仓库，不可信：第一次运行前和命令、目录、环境变量改动后都要确认，同意过的（哈希）随会话保存。“Edit run configurations…”没有文件时按识别结果写一个再打开。`yc_pty_open` 可以不开交互 shell，而用 shell 执行一条命令（`$SHELL -l -c`，Windows 用 PowerShell 的 `-Command` 或 `cmd /d /c`）。

## 终端图片

- 终端 Kitty 图片：用 Wuffs 解码（见上表），解码后的图片存储限制为 64MB。

- **终端输入排队写**（C2，2026-11-30）：每个终端一个输入队列，最多 `YC_PTY_INPUT_MAX`（1 MB）在等；放不下的这次写入整个丢掉，`yc_pty_write` 返回 false，core 提示 `core-term-input-dropped`。POSIX：能写多少写多少，剩下的留在队列里，`uv_poll` 加上可写事件等终端再收，不再在 loop 上睡眠重试；输出结束时队列清空。Windows：输入由单独的写线程 `WriteFile`，关闭时先通知它，卡在 `WriteFile` 里的用 `CancelSynchronousIo` 取消。`test_pty`：一个不读输入的程序，2 MB 的写入立即返回，超出的被拒。

- **git 失败和取消**（A4、C5，2026-11-30）：Git 视图、文件树字母、分支卡片、快速打开、搜索在 git 失败时显示原因并保留旧数据，暂时性的失败自动重试（`core.md`）。推送、拉取、获取进行中时提交卡片的转圈旁边有“取消”（`CMD_GIT_CANCEL`）。目录超过 4096 项时文件树最后一行是“还有 N 项没有列出”（B6；自测 LIMITS：4100 个文件的文件夹列出 4096 个，说还有 4 个）。搜索结果按文件折叠不再限 64 个（B5）。

## 工作树第 4 步：界面（2026-11-30）

- **草稿的“在哪里运行”**（`composer.c` 的 `where_picker`）：输入框底部的块，菜单是“项目目录 / 新工作树 / 已有的工作树（`model_worktrees` 解析 `RK_REPOS` 的 W 行，最多 32 个，菜单自己滚动）”；选了新工作树时多一块“从…开始”（当前提交 / 远程的默认分支（先获取） / 本地分支，来自 `RK_BRANCHES`）；新工作树且项目目录有未提交的改动时菜单底部是“带上 N 个未提交的改动”。选择记在项目上（`ui_project.where_*`，随会话存档的 `where`），没有记过时用设置 `git.worktreeStart`（Git 页“工作树”组：当前提交 / 远程默认分支）。发送时 `CMD_NEW_THREAD` 的 blob 带上选项（`draft_wt_opts`）；已有的工作树是 `{"existing": 路径}`，core 只把它设成会话的文件夹，不建也不登记（删除会话时不会删它）。
- **会话开始后**：同一位置是一个块，显示分支（悬停是路径），菜单：在访达中显示、复制路径、在这个工作树里新建会话。不再有英文字面量 “worktree”（A9）。
- **Git 视图的工作树组**：行上显示状态（改动数、领先几个、已合并），不是 ycode 建的（不在 `yc_worktrees_dir()` 下）标“外部”；右键：在这个工作树里新建会话、在访达中显示（`CMD_REVEAL`：core 在 IO 车道确认是文件夹后打开）、复制路径；ycode 建的且有会话在用的多一个“和它的会话一起删除…”（会话的删除对话框）。最多 64 行，再多写“还有 N 个”。core 只为前 12 个工作树算状态（每个两个 git 命令），其余的显示 -1（不显示），所以 30 个工作树时 git 命令数有上限（`gitrepos.c` 的 `WT_DETAILS`）；`count_changes` 原来用的 static 数组在两个线程同时跑时会冲突，改成堆上分配。
- **git 的环境**：启动 git 前去掉 `GIT_DIR`、`GIT_WORK_TREE`、`GIT_INDEX_FILE`、`GIT_CONFIG_COUNT`、`GIT_CONFIG_KEY_*`、`GIT_CONFIG_VALUE_*`、`GIT_CONFIG_PARAMETERS`（`yc_run_env_drop`）；和远程打交道的（fetch、push、pull、ls-remote、clone）再加 `GCM_INTERACTIVE=never`、`SSH_ASKPASS_REQUIRE=never`，用户没设 `GIT_SSH_COMMAND`/`GIT_SSH` 时加 `GIT_SSH_COMMAND=ssh -o BatchMode=yes`。
- 自测 WTPICK（草稿选新工作树、从分支 side 开始，再在这个工作树里开第二个会话）、WTLIST（30 个工作树，900×700 截图）。
- **位置和分支前缀**（12-02）：设置的 Git 页“工作树”一节多两行文本（`settingsview.c` 的 `CTL_TEXT`，`ui_pref_text` / `ui_pref_set_text`：键 `worktree.location`、`worktree.branchPrefix`，回车或离开输入框时存，重置回默认）。core 读 `yc_setting_str`：位置在设置载入和每次改动时交给 `base/util.c` 的 `yc_worktrees_dir_set`（要绝对路径，`~` 算家目录；相对路径当没设；有锁，池里的任务也读它；测试的 `YCODE_WORKTREES_DIR` 优先），空着时建在各项目的 `.worktrees` 里（12-03 起的默认，占位文字写 `<项目>/.worktrees`；存储页这时写“建在各项目的 .worktrees 文件夹里”，并在每个项目（最多 500 个）的 `.worktrees` 里找不认识的文件夹）；只影响新建的，以前的留在原处；前缀经 `yc_wt_prefix_ok`（git 认的字符、不以 `-` `/` `.` 开头、没有 `..` `//` `@{`、不以 `.lock` 结尾、最长 40）过一遍，不合格就用默认 `ycode/`；前缀的第一段恰好是一个已有分支名时把 `/` 换成 `-`（原来只对 `ycode`）。单元测试 `test_ignorepat`，自测 WTPREFS（不带 `YCODE_WORKTREES_DIR` 跑）。
- **建不了时置灰**（12-02）：资源 `RK_WTCAN`（GIT 车道，`worktree.c` 的 `yc_res_wtcan`）：`git --version` 早于 2.17（问一次）、`rev-parse` 说是裸仓库、本文件夹的 git 目录和公共 git 目录不是同一个（它自己就是一个链接工作树）、`HEAD` 还没有提交、不是仓库，各给一个原因（消息 id），能建是空。草稿的“在哪跑”菜单里“新工作树”就灰掉，下面一行写原因；原来选着的退回项目文件夹。自测 WTCAN（项目本身是 `git worktree add` 出来的，截图 `wt-cannot`）。
- **状态栏的工作树图标**（12-02）：状态栏的分支项在它说的文件夹是某个会话的工作树时画工作树的图标（两个连着的方框，`ui_icon_worktree`，Git 视图的工作树行也用它），否则是分支的。自测 WTPREFS 的 `icon`。
- 没做：行上的“打开”悬停按钮。


## 工作树第 5 步：把结果拿回来，A11（2026-11-30）

- **状态**：`RK_WTSUMMARY` 多了 `behind`（`rev-list --count HEAD..<基线>`）和 `conflicts`（`git merge-tree --write-tree --name-only --no-messages <基线> HEAD`，git 2.38 起；退出码 1 时第一行之后每行一个冲突文件；更老的 git 是 -1，不显示）。基线是 worktrees 行的 `base_ref`（当前提交起的是项目当时的分支名，远程默认分支起的是 `origin/<分支>`）。工作树块的菜单顶上一行“↑3 ↓12 · 可以干净合并 / N 个文件会冲突”。
- **应用到项目目录**（`CMD_WORKTREE` `YC_WT_APPLY`，seq 1 连未提交的一起；`worktree.c` 的 `back_work`）：项目目录有已跟踪文件的改动就拒绝（不替用户 stash）；工作树有改动（含未跟踪）而没勾“连未提交的一起”就请先提交，勾了就在工作树里拍一个 checkpoint 提交（`refs/ycode/<安装 id>/apply/t<会话>`，用完删掉）代替分支头；项目目录里 `git merge --squash --no-commit`。冲突时 `git reset --merge` 撤回，说明里列出冲突的文件（最多 20 个），项目目录不留半截的合并。成功后改动在项目目录里是已暂存、未提交的；工作树和分支都不动。
- **更新到基线**（`YC_WT_UPDATE`）：基线是 `origin/…` 时先获取（60 s，失败就用本地已有的）；工作树有已跟踪文件的改动就请先提交；工作树里 `git merge --no-edit <基线>`（不 rebase）。冲突留在工作树里（`t->wt_merging`，`EV_WORKTREE` 的 i2），说明里列出文件；菜单换成“把冲突交给 agent”（发一条固定的消息）和“撤回合并”（`YC_WT_MERGE_ABORT`：`git merge --abort`）。同一仓库的这些操作和创建、删除一样走 GIT 车道的串行键，KEEP；会话在运行或已有一个在做时拒绝。做完让两个文件夹的 git 资源重算（`yc_git_changed_at`）。
- **A11**（回退和共享文件夹）：回退确认框用 `RK_AGENTCHG` 的 `n = 1`（这个会话最后一个 checkpoint 对现在的工作区）数出之后被改过的文件，有就警告并把“保留文件”作为主按钮；同一文件夹里有别的会话在运行时只能回退对话（不出现“回退”按钮）。独占工作树的会话照旧。
- 自测 WTAPPLY、WTUPDATE、REVERTSHARED（第 24 组）。
- **待验收栏上的按钮**（12-02）：工作树会话的这一轮在验收时，栏上多“应用到项目目录”（`YC_WT_APPLY`，不连未提交的）；合并基线留了冲突时换成“把冲突交给 agent”和“撤回合并”。工作树块的菜单里照旧都有。自测 WTAPPLY 的 `bar`（打开那一轮的改动，看到按钮再应用）。
- **Git 视图的工作树行**（12-02）：悬停时右边出现“打开”（右边的计数让开；指针移到按钮上仍算悬停，照会话行的做法用上一帧的位置）：有 ycode 为它建的会话就选中那个会话，没有（主工作树、外部的）就在那里新建会话。右键菜单多“打开它的会话”，以及和工作树块菜单、待验收栏一样的“应用到项目目录 / 连未提交的一起 / 更新到基线”，合并留了冲突时换成“把冲突交给 agent / 撤回合并”。修了一处标错：原来把“当前看的文件夹”当成主工作树，从工作树里看时它被叫成“主工作树”、项目目录反被标“外部”；现在主工作树按 git 列出的第一个算，“当前”只是标记。自测 WTROW（截图 `wt-row`）。另修一处：git 列出的是解析过符号链接的路径，ycode 的工作树目录和会话记的是设置里的原样（macOS 的 `/var`、`/tmp` 都是链接），两边对不上时 ycode 建的工作树被标成“外部”、行也找不到它的会话；现在 `gitrepos.c` 在池里把工作树目录解析一次，落在它下面的行改写成会话记的那种写法再交出去（“当前”仍按 git 的原样和 toplevel 比）。
- **删除时连分支一起删**（12-02）：删除对话框在分支有自己的提交时多一个勾“连分支 X 一起删：它的 N 个提交会丢掉”（默认不勾）；勾了 `CMD_DELETE_THREAD` 的 i1 是 2，删除步骤的 `DEL_BRANCH` 就算有自己的提交也删（仍按 tip 比较着删，期间动过的不删），只有这一处会这样。自测 WTDELBRANCH（在工作树里提交一次再删，Windows 上跳过：测试用 sh 提交）。

## 冲突、最近的提交（F7，2026-12-01）

- **冲突**：`src/text/conflict.c`（纯函数，`test_conflict`、`fuzz_conflict`）找出 `<<<<<<<` / `=======` / `>>>>>>>` 块（diff3 的 `|||||||` 基线不算进任何一边；块里又出现 `<<<<<<<` 的不算完整的块），解决一块就是用“我的 / 对方的 / 两边都留（我的在前）”替换整块，别的字节不动。资源 `RK_CONFLICTS`（root、文件；IO 车道，文件 8 MB 以内，每边最多 4 KB）列出每块的行号和两边；`CMD_CONFLICT_TAKE` 在 GIT 车道（按文件夹串行，KEEP）读文件、解决、先写临时文件再改名，一块都不剩时 `git add` 标成已解决。Git 视图里冲突文件（U）的行点了打开 diff 的同时打开“X 的冲突”对话框：每块两边各显示前 6 行，三个按钮；底部是“让 agent 解决”（给这个文件夹上的会话发一条固定的话）和“关闭”。
- **最近的提交**：分支卡片的“历史…”打开对话框：`RK_LOG`（`git log -50`，GIT 车道，仓库变了重算）的每一条（标题、短 id、作者、时间），“查看”看那次提交：`RK_COMMIT`（`git show --stat --patch`，512 KB 截断并注明，oid 只认十六进制）按行着色（加、删、`@@`），只构建看得见的行（`cui_virtual_list`），高度跟内容走、最多 460。
- 自测 GITHIST（run.sh 在一份复制的仓库里做出一次真实的合并冲突）：提交列出、补丁显示（截图 `history`），冲突列出（截图 `conflicts`），“两边都留”后文件里两边都在、没有标记、已暂存。

## 工作树的 setup（工作树第 6 步的一部分，2026-12-01）

- `.ycode/run.json` 可以写 `"worktree": {"setup": "pnpm install --frozen-lockfile", "wait": true}`（`wait` 默认 true）。core 的解析把它作为一行名字是 `\x01setup` 的特殊配置放进 `RK_RUNCONFIGS`（终端面板的运行配置里不显示），写错了在问题里报。
- 在新工作树里发草稿时（`ui_send_draft`）：项目有 setup 且这条命令没同意过 → 先问（“在新工作树里运行这个项目的 setup？”，命令原样显示，“运行 / 不运行，直接创建”），同意按“文件夹 + 命令”的哈希记住（和运行配置同一张表，随会话状态保存），命令改了再问。同意了命令放进工作树的选项（`setup`、`wait`），**确认发生在动 git 之前**。打开草稿时刷新一次 `RK_RUNCONFIGS`，发的时候用的是 run.json 当前的内容。agent 经 MCP 开的工作树不跑 setup（core 不知道用户的同意）。
- core 在 `worktree add`（和带上改动、复制 `.worktreeinclude`）之后，在新工作树里用 `$SHELL -c` 跑它，截止时间是这个任务的 10 分钟，环境变量 `YCODE_PROJECT_ROOT`、`YCODE_WORKTREE_PATH`、`YCODE_WORKTREE_BRANCH`、`YCODE_THREAD_ID`、`YCODE_WORKTREE_SLOT`（这个项目里有工作树的会话数加一，近似“最小空闲序号”，用来错开端口）。输出合并，留最后 4 KB。设计里说在终端标签里跑，这里是子进程，输出显示在卡片上。
- 成功：对话里加一条“setup 已运行”，消息交给 agent。失败且 `wait`：工作树保留，状态 `YC_WT_SETUP_FAILED`，消息等着；对话里的卡片显示输出的末尾（高度跟内容走，最多 140，滚到末尾）和“再运行一次 setup”（`YC_WT_SETUP_AGAIN`：只跑 setup）、“不管它，继续”（`YC_WT_SETUP_SKIP`）。失败而 `wait` 为 false：记一条说明，照常开始。
- 自测 WTSETUP（截图 `wt-setup-failed`）；`fuzz_runconfig` 的语料加了 `worktree` 字段。存储页和自动清理还没做。

## 存储页和自动清理（工作树第 6 步的其余，2026-12-01）

- 设置里新的“存储”页（`views/storageview.c`）：按项目列出 ycode 建的每个工作树（已移除的项目单独一组）：分支、路径（`~` 和中间省略）、状态、最近一次在里面工作的时间、占用的空间（`RK_DIRSIZE`，BULK 车道逐个文件累加，最多 50 万项，超过写“≥”；只为构建出来的行要，最多列 100 个），操作“保留”（自动清理不动它）、“显示”、“删除”（和删会话时一样拍快照，30 天内可以“恢复”）；30 天内删除的显示“恢复”（`git worktree add` 回原路径：分支还在就检出它，不在就从快照建，再把快照里的文件放回去）。工作树根目录下 ycode 不认识的文件夹（`<根>/<仓库>/<文件夹>` 两层里没登记的）另列一组，可以“显示”“移到废纸篓”（只认根目录下的路径）。数据是 `RK_STORAGE`（IO 车道：数据库只读连接里的登记表加上扫描根目录），每次打开页面重新要一次；操作走 `CMD_STORAGE`（`YC_STORE_KEEP` / `_DELETE` / `_RESTORE` / `_TRASH`）。
- 自动清理：设置“Git > 工作树 > 多少天后清理工作树”（`git.worktreeCleanDays`，默认 0 = 关）。core 每小时看一次（`YCODE_WT_CLEAN_EVERY` 可改）：就绪、ycode 建的、没勾保留、项目还在、最近活动早于 N 天的（`yc_store_wt_idle`），再在 GIT 车道确认没有未提交的改动（`git status --porcelain` 为空）且分支已合并进它的起点（`merge-base --is-ancestor`），然后照“删除”的步骤删掉（有快照，可以恢复）；有会话正在里面运行的不删。
- 自测 STORAGE（截图 `storage`）：工作树和一个陌生文件夹列出来，删掉（行变成已删除、文件夹不在）再恢复（回到就绪、文件夹回来）。单元测试：自动清理的候选不含“保留”的、存储的 JSON 带着保留标记。

## stash（F7，2026-12-02）

- 提交记录对话框（分支卡片的“提交记录”）在提交列表下面多一节“暂存（stash）”：“暂存改动”（`git stash push --include-untracked`，没东西可存时说明），每个 stash 一行（消息、`stash@{N}` 和时间），“查看”（`RK_COMMIT` 认 `stash@{N}`，跑 `git stash show --stat --patch --include-untracked`，同一个补丁视图，标题“暂存 stash@{N}”）、“应用”、“应用并删除”（pop）、“删除”（drop，点一次变成“确定删除？”，再点才删）。
- 数据是资源 `RK_STASHES`（GIT 车道，`git stash list` 最多 50 条，监视 root）；改动类走 `CMD_GIT_STASH`（`YC_STASH_PUSH / APPLY / POP / DROP`，修改类任务按仓库排队、不丢；失败时 toast 里是 git 的原话，比如 pop 冲突）。`stash@{N}` 和推送的消息都校验过（消息不能以 `-` 开头、最长 200）。
- 自测 GITSTASH：改 README.md → 暂存（文件回到提交时的样子，列出一个）→ 看补丁（截图 `stash`）→ pop（改动回来，列表空）。
