# 搜索、Git 视图、分支、终端、运行配置

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 已做

- 侧栏搜索（`searchview.c`，照 Winc 的面板）：查找框里有展开替换的箭头、Aa / ab / .* 开关和过滤；过滤展开“包含”“排除”（逗号分隔的 glob，`searchmatch.c` 的 `yc_search_path_ok`，`CMD_SEARCH` 的 s3）和“也搜被 git 忽略的文件”；结果按文件分组、计数胶囊、行号，悬停可从列表移除。
- Git 视图（`gitview.c`）：文件夹 / 分支一行；“更改”和“未跟踪的文件”两组，组和文件都有勾选框，只提交勾选的（`CMD_GIT_COMMIT` 的 s2 是路径列表），未跟踪的文件默认不勾选（同 Winc）；文件夹里还有别的 git 仓库时（`core/git/gitrepos.c`，资源 `RK_REPOS`，最多 4 层、32 个），当前仓库的改动放在带“Current”的仓库行下面（浅色底），有改动的其他仓库列出各自的文件（点开文件），没有改动的归在“Repositories without changes”，嵌套仓库不会出现在当前仓库的未跟踪文件里、也不会被提交；提交卡片上方是工作树一组（`git worktree list`：当前的、分支、未提交的改动，或“merged” / 领先几个提交）；悬停换成“打开”和“放弃更改”（`CMD_GIT_DISCARD`，未跟踪的移到废纸篓，先确认）；底部提交卡片有“修改上次提交”和“提交并推送”。改动列表和文件文本都是资源（见“架构约定”），列表变了按路径保持选中的文件；文件树的 git 字母不再每 3 秒轮询，由目录监视推送。
- 状态栏的分支（`branches.c`）：点开分支卡片，搜索或新建分支、拉取 / 推送 / 获取、新建工作树，本地 / 远程 / 标签三组（资源 `RK_BRANCHES`；`CMD_GIT_SWITCH`、`CMD_GIT_PULL`、`CMD_GIT_FETCH`）。
- 终端面板（`termpanel.c`）：A 里是内容区下面的独立卡片（侧栏保持全高），C 里是线程页旁边面板的一个标签（同一个组件，`M.panel_term`；显示与否一律走 `ui_term_show` / `ui_term_shown`，⌘J、标题栏、状态栏、启动台都打开面板里的终端，C 不画底部卡片，最大化用面板自己的 ⤢）；上方的缝拖动调高度（至少 96，编辑区留 120），最大化时取代内容区，可隐藏；终端属于 root（项目目录或某个 worktree），不属于线程：同一个 root 的线程共用这些终端，在它们之间切换时终端不动；没有项目或线程再用这个 root 时，core 结束它的 shell（`yc_term_reclaim`），UI 回收面板和模拟器（`ui_term_reclaim`）。每个 root 最多 `YC_TERMS` 个终端，最多 64 个 root 同时开着终端（再多就提示）；`CMD_TERM_*` / `EV_TERM_*` 的 `thread` 字段放的是 root，i3 是终端序号，seq 是 UI 给的代号（旧 shell 的退出不会落到新终端上）；颜色跟随主题（文字、背景、16 个 ANSI 色）。选中和复制（`term.c` 的 `selection_input`，2026-11-29）：用 libghostty-vt 的选区手势（拖动按格、双击按词、三击按行，⌥ 拖出矩形块）和它自己记的选区（跟着内容走，输出滚动时不跑），按住拖出上下边缘时每 50 ms 滚一行，按住时滚滚轮选区跟着延伸；⌘C / ⌘A（其他平台 Ctrl+Shift+C / A，Ctrl+C 留给 shell）、右键菜单的复制 / 粘贴 / 全选；复制用它的 formatter（被折行的合成一行、去掉行尾空白）；打字或粘贴时选区清掉。自测 TERMSELECT（隐藏窗口没有焦点，用 `YCODE_SELFTEST_FOCUS`）。拆分：一个标签里最多并排 4 个终端，各有一条带名字和关闭按钮的窄条。尺寸变化时（面板最大化 / 还原、拖窗口或分隔线）终端的网格先不变、裁着画（比画布高时底部对齐，提示符在视野里），新尺寸保持 `RESIZE_SETTLE`（120 ms）后才真正 resize（`term.c`，`ui_term_test_resizes` 计数）：原来每帧 resize，文字每帧重新折行、shell 每帧收到 SIGWINCH 重画提示符，C 的面板最大化一次要 resize 十来次。
- 运行配置（`core/term/runconfig.c`，照 Winc）：`.ycode/run.json`（`configurations`：name、command、args、cwd、env，允许注释），没有这个文件时从项目根目录的文件识别（Node、Rust、Go、Python、Zig、CMake、make、just；Winc 还认的其他种类没有做）。标签栏右侧选配置、运行 / 再次运行、停止；每个配置一个标签，再次运行替换它，结束后保留输出。命令来自仓库，不可信：第一次运行前和命令、目录、环境变量改动后都要确认，同意过的（哈希）随会话保存。“Edit run configurations…”没有文件时按识别结果写一个再打开。`yc_pty_open` 可以不开交互 shell，而用 shell 执行一条命令（`$SHELL -l -c`，Windows 用 PowerShell 的 `-Command` 或 `cmd /d /c`）。

## 终端图片

- 终端 Kitty 图片：用 Wuffs 解码（见上表），解码后的图片存储限制为 64MB。

- **终端输入排队写**（C2，2026-11-30）：每个终端一个输入队列，最多 `YC_PTY_INPUT_MAX`（1 MB）在等；放不下的这次写入整个丢掉，`yc_pty_write` 返回 false，core 提示 `core-term-input-dropped`。POSIX：能写多少写多少，剩下的留在队列里，`uv_poll` 加上可写事件等终端再收，不再在 loop 上睡眠重试；输出结束时队列清空。Windows：输入由单独的写线程 `WriteFile`，关闭时先通知它，卡在 `WriteFile` 里的用 `CancelSynchronousIo` 取消。`test_pty`：一个不读输入的程序，2 MB 的写入立即返回，超出的被拒。

- **git 失败和取消**（A4、C5，2026-11-30）：Git 视图、文件树字母、分支卡片、快速打开、搜索在 git 失败时显示原因并保留旧数据，暂时性的失败自动重试（`core.md`）。推送、拉取、获取进行中时提交卡片的转圈旁边有“取消”（`CMD_GIT_CANCEL`）。目录超过 4096 项时文件树最后一行是“还有 N 项没有列出”（B6）。搜索结果按文件折叠不再限 64 个（B5）。
