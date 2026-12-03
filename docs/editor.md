# 编辑器、文档、差异、Markdown 预览

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 大文件和停放的文档

- 大文件：超过 1MB 的文本文件，core 只回 `FILE_LARGE`，不读内容；编辑器在自己的线程（`uv_thread`）里打开，期间显示转圈。不超过 64MB 的读进内存，可以编辑，磁盘上被原地改写也碰不到打开的文本；更大的只读，用 mmap 映射，磁盘上改动后重新打开（原地截断时，在重新打开之前读到被截掉的部分仍可能 SIGBUS）。1.3 GB、1677 万行的文件冷启动约 2 秒，不卡界面。超过 2MB 的文件不算代码块，所以没有折叠和粘滞行。

## （续）

- 停放的文档：窗格换文件或关闭时，文档"停放"在内存里（`editor.c` 的 `put_away` / `take_parked`，按放入顺序，最多 32 个）：有未保存改动的一定留下，干净的不超过 8 MB 也留下（满了先关最早的干净文档）。再打开那个文件时连同撤销记录、光标、滚动位置当帧就回来，停放期间磁盘上有了新版本（`RK_FILE` 的版本和停放时记下的不同）就合并进去；文件的副本还没到时编辑器照常显示停放的文档（`ui_editor_has`），所以切换标签不会空一帧。关闭标签也不会丢未保存的改动。备份（设计 14 节）：每 2 秒把有未保存改动的文档发给 core（`CMD_BACKUP_SAVE`），core 存到数据目录的 `backups/`（`core/fs/backup.c`，先写临时文件再改名）；编辑器从磁盘打开文档时取一次 `RK_BACKUP`，和磁盘不同就当成一次编辑放进去（显示未保存，撤销回到磁盘的版本），和磁盘相同就删掉它。保存、撤销回磁盘的内容、或干净地关闭文档都会删掉备份；崩溃和带着未保存改动退出都会留下它。

## 编辑器

- 编辑器的右键菜单（照 Winc 的分组）：转到定义、查找用法｜添加书签、删除书签、书签列表（⌘F3）｜格式化文档（⇧⌥F）、修复问题（还没有诊断，灰掉）｜剪切、复制、粘贴、复制引用（`path:10-12`，⇧⌥⌘C）｜“Ask the agent about this”（把选区带着路径和行号放进线程的输入框：文件所属的线程，否则选中的线程，否则项目最新的线程）、注释。没有选区时剪切、复制作用于整行。
- 书签（`text/bookmarks.c`，翻译自 Winc）：F3 切换，行号栏左侧有标记，⌘F3 在快速打开里列出（以 "*" 开头）；`yc_text_listen` 让书签跟着每次编辑（撤销也算）移动，删掉的行带走书签；关闭文件后在本次运行内保留。
- 格式化（`core/fs/format.c`、`formatters.c`）：按扩展名找本机装的格式化工具（clang-format、rustfmt、gofmt、ruff/black、prettier（项目自己的 `node_modules/.bin` 优先）、shfmt、zig fmt、stylua、swift-format、taplo），文本从数据目录的临时文件经 stdin 传入（`yc_run_stdin`），并告诉它文件的真实路径，所以项目的配置照样生效，项目里不写临时文件；结果作为一次编辑放进去，格式化期间改过文本就丢弃结果。
- 查找条的“只显示匹配的行”：开着时行只剩有匹配的那些（`row_of` / `line_of_row` 外加一层，折叠暂时不起作用），关掉或关闭查找条就恢复。
- 选区照 Winc：每行一块，相邻行的块相连，只有露在外面的角是圆角；选区里的空格画成点。
- 编辑器：多光标（⌥⌘↑↓、⌥ 点击、⌘D）、括号匹配、⌘/ 注释、粘滞行和折叠（`syntax/scopes.c`，⌥⌘[ / ⌥⌘]；折叠和展开有 160 ms 的动画：块下面的内容从首行后面滑上去，结束时才真正折叠，展开反过来）、光标滑动（设置菜单里的 Caret movement，默认关，同 Winc；只在主动移动时滑：方向键、点击、跳转，打字、删除、粘贴、撤销带来的移动直接到位（按 history 版本判断），否则光标落后于文字、前后跳）。行号栏的顺序是 行号 | 改动标记 | 折叠箭头 | 正文；行号栏和折叠块上是普通箭头指针，正文上是 I 形。滚动：最多滚到最后一行贴着底边（2026-11-29 起不再能把最后一行滚到顶上）；长行可以左右滚动（触控板横向、⇧ 加滚轮、底部的横向滚动条、光标移出视图时跟过去、拖选到左右边缘），范围是这个文档里画过的最宽的一行（只量画出来的行，不扫全文；一行最多画 `MAX_DRAWN` 2048 字节，再往后不画也滚不到）；正文在行号栏处裁掉，粘滞行一起横移。自测 HSCROLL。
- 差异标签：默认左右双列（左 HEAD 或 turn 之前，右工作区），CUI 的 `cui_diff_view` split 模式，窄于 560 时自动退成单列；工具栏有路径、第几处改动、打开文件、上一处 / 下一处、上一个 / 下一个文件、双列 / 单列切换。

## Markdown 预览和图

- Markdown 预览（`mdpreview.c`）：正文最宽 880、居中；左侧大纲指示条，停留 200 ms 展开标题列表（160 ms），点击滚到标题并闪一下，图钉钉在正文左侧。文字取编辑器的当前文本（`ui_editor_live_text`：按 history 版本拼成一块，没保存的修改也在），没有文档时才用文件的副本；分区按版本算一次，不每帧哈希。分栏时和源码同步滚动：锚点是 CUI 报告的顶层块（`cui_markdown_blocks`：块的首字节和上一帧的位置），块之间按行插值；谁被人动了谁带头（预览被滚动后 0.3 s 内带头，连它的滑动一起跟），另一边无动画地跟上，跟上的结果下一帧当作新的基准，不回头带对方（自测 MDSYNC、MDSPLIT）。图片：单独成段的图片（CUI 的 `cui_markdown_opts.image`）按 Markdown 文件所在目录解析路径（`base/util.c` 的 `yc_path_resolve`：%xx、?#、`.`/`..`，出了文件夹、URL、data: 不显示，照旧是替代文字），资源 `RK_IMAGE`（core 在 IO 车道读文件（最多 20 MB）、用 `media/image.c` 解码 PNG/JPEG、按需要的像素缩到 512/1024/2048，发 RGBA），UI 的 `look/pictures.c` 做成纹理后把像素从注册表拿走（`ui_res_take`），最多 64 张、96 MB，按最近使用淘汰；按文件里的像素当点数显示，不超过正文宽；等的时候是骨架，失败显示替代文字和原因（自测 MDIMAGE，`fuzz_image`）。行内的图片见下面“文字中间的图片”。```mermaid 的常用种类都画成图：flowchart / graph、sequenceDiagram、classDiagram、stateDiagram(-v2)、erDiagram、gantt、pie、journey、timeline、gitGraph、mindmap（`diagram/` 解析排版成场景，`views/diagram.c` 画在一张画布上：颜色是角色，取主题的，半透明的底下先垫一层不透明的；按源码缓存 32 个紧凑的场景；比正文宽时缩小到 0.6，再宽就横向滚动），预览和对话的代码块都走它（CUI 的 `cui_code_block_fn` 返回 false 时用 CUI 自己的代码块）；别的种类（quadrantChart、xychart、sankey 等）和解析不出来的照旧显示代码（单元测试 `test_mermaid`，自测 MDMINDMAP 和 `tests/unit/data/mermaid/all.md` 的十一种，`fuzz_mermaid`、`fuzz_mindmap`）。

## 语法高亮

- 语法高亮（见上表）。Winc 的词法器有两处已知怪癖，照原样保留以和 Winc 显示一致：token 偶尔乱序，插值在行内没闭合时只推算状态和完整切分的结果不同（见 `tests/fuzz/fuzz_syntax.c` 的注释）。

- **停放区满时不丢改动**（A3，2026-11-30）：停放区最多 32 个文档、文本合计 256 MB（`PARK_BYTES_MAX`）；放不下时先挤掉最旧的干净文档，全是有改动的就挤掉最旧的一个，挤之前把全文写进它的备份（`evict_doc` 发带全文的 `CMD_BACKUP_SAVE`，并且不删备份），下次打开这个文件时照常从备份恢复。自测 PARKFULL 用 `ui_editor_test_park_max(2)` 把上限改小。

- **原子写**（A6，2026-11-30）：保存和全局替换都走 `yc_write_atomic`（`base/util.c`）：`realpath` 找到真实文件，临时文件建在它旁边，`fsync` 后改名替换，权限位照旧；符号链接保存后还是链接，指向的文件内容变了。

## `editor.c` 拆开（S1，2026-11-30）

行为不变的拆分：`editor.c`（文本、光标、选区、撤销、保存、每帧）、`find.c`（查找条、命中、替换）、`fold.c`（块、折叠和动画、行和过滤）、`park.c`（文档的打开，含大文件的读取线程、停放、关闭、备份、磁盘上的变化；R1 的例外登记从 `editor.c` 改到这里）、`edmenu.c`（右键菜单的动作）。共用的东西在 `editor_internal.h`：`ed_doc`、`D`（当前窗格的文档）、查找状态 `FD`（类型 `ed_fd_state`）、停放区和各文件互相调用的函数。拆分是脚本做的（按段落的标记切开，跨文件用到的 static 去掉 static、原型放进头文件），名字没改。函数内 static 的缓存收进 `ed_doc`、`FD` 改成每个文档一份，留到 U12 跟分析线程一起做。

## 文档分析线程（U12 第一部分，2026-11-30）

`src/ui/editor/analysis.c`：编辑器自己的一个线程，按文档的快照算折叠块和符号（大纲），不碰 CUI。任务是一块 blob（交出去后 UI 线程不再碰），带文档的 id（`ed_doc.uid`，打开时分配）和历史版本；同一文档排队中的旧任务被新的替换（标志合并），队列 8 个、满了丢最旧的；结果 16 个、满了丢最旧的；共享的只有这两个列表和一个锁（`an_lock`），持锁期间不调别的、不分配。UI 每帧在 `refresh_blocks` / `ui_editor_symbols` 里取结果（`ed_an_collect`），版本对不上或文档没了就丢。64 KB 以下的文本照旧在 UI 线程上当场算；更大的在文本停止变化 300 ms 后提交（第一次打开时立即），期间显示上一版的块和符号。块只算 2 MB 以内、符号 4 MB 以内（和以前一样）。符号原来是函数里 static 的一份缓存，两个窗格互相覆盖，现在每个文档一份（`ed_doc.syms`）。`yc_symbols` 的正则在线程启动前在 UI 线程上编译一次（`compile_once` 不是线程安全的）。`type-src`（1.5 MB 的 C 文件）每帧 p95 2.71 → 0.45 ms，最慢一帧 9.73 → 1.38 ms；UI 线程上分析部分最长 2.55 → 0.40 ms（只剩复制快照）。查找和备份还没接进来。

## 每个文档自己的查找状态（U12 第二部分，2026-11-30）

查找条的状态（`ed_fd_state`：开没开、查找词、开关、命中）从一个全局的 `FD` 改成每个文档一份（`ed_doc.fd`，`FD` 是 `D.fd` 的宏）。两个窗格显示两个文件、查找条都开着时，原来每帧互相把对方的缓存作废、各重搜一遍（自测 FINDPANES 在共享状态下 1.5 s 里重搜 36 次），现在搜过一次就不再搜（`ed_find_runs` 计数为 0）。行为上的变化：窗格换到另一个文件时，查找条跟着文档走（换回原来的文件时它还在），不再停在新文件上。查找本身后来进了分析线程（见下面第三部分）；备份还在 UI 线程上。

## 大文本的查找进分析线程（U12 第三部分，2026-12-02）

先量：新基准 `typefind`（`tests/bench.sh typefind`：9 MB 的 `sqlite3.c`，查找条开着“sqlite3”，每帧打一个字）p95 8.88 ms、中位 7.1 ms，超出 4 ms 的预算；原因是查找条每帧调 `find_update`，文本一变就整篇复制再搜一遍（`typefind-searches` 300 帧 301 次）。现在：查找条和编辑器每帧调 `find_update_frame`（`find.c`）：64 KB 以下照旧当场搜；更大的把快照和编好的模式（`yc_search_pat`，交出去后 UI 线程不碰；`text/` 的查找和正则没有静态状态）作为一个任务交给分析线程（`analysis.c` 的 `ed_an_find`：和折叠块的任务分开排，同一文档排队中的旧查找被替换，队列满时丢最旧的）。新的查找词或开关立即提交；文本改动后等 `FIND_SETTLE`（150 ms）不再变化才提交，期间显示原来的命中（超出文本末尾的去掉）。结果在 `ed_an_collect` 里交给文档：只认这个文档最近一次提交（`fd.pend_gen`），文本在这期间又变了也先收下，停手后再搜一次。查找条自己的动作（下一个、替换、全部替换）和测试钩子仍用同步的 `find_update`（拿准确的位置，一次点击一次）。结果：`typefind` p95 1.42 ms、中位 0.30 ms，打字期间 UI 线程不搜（`typefind-searches` 1，是打开时那一次）。自测 FINDBIG（5000 行各有一个 needle 的 140 KB 文件：线程算回 5000；打一个后停手算回 5001；两次都在线程上）。备份（每 2 秒整篇复制比较）还在 UI 线程：`type`（9 MB）p95 1.23 ms 在预算内，但最慢一帧 5.13 ms（300 帧里有两次备份），单帧超过 4 ms，p95 的预算没破，所以暂不动；要动就照查找的做法交给分析线程。

## 文件内检查（lint 第 1 步的核心，2026-11-30）

`src/syntax/lint.c` 的 `yc_lint`（纯函数）：括号不配对（词法器的 string、escape、comment token 盖住的不算代码；第一处对不上的就是唯一的问题，不连锁；C 的 `#if/#elif/#else` 每个分支从 `#if` 时的栈开始，各分支结束时不一样就整个文件放弃这条规则）、文件末尾还开着的字符串或块注释（报在它开始的那一行）、合并冲突标记（`<<<<<<<`、单独一行的 `=======`、`>>>>>>>` 依次出现才算，Markdown 的标题下划线不算）、JSON 语法（yyjson 的错误和位置；所有 `.json` 都允许注释和尾逗号，只查 `.json`/`.jsonc`，不查 `.ndjson`）、注释里的 TODO / FIXME（信息级，只进列表）。超过 2 MB 不查；一行超过词法器读的长度时括号和“末尾还开着”两条放弃。括号和“末尾还开着”只对信得过的语言：C、C++、Rust、Go、Java、C#、Kotlin、Swift、Dart、Scala、Lua、Zig。**零误报门槛**（`test_lint`）：ycode 的 `src/`、`sqlite3.c`（按顶层的 `}` 切成 2 MB 以内的几段）、Winc 的源码、词法器的样例、`sources/` 下几个项目的抽样（每次 1500 个文件；`YCODE_LINT_GATE=all` 全量，6.5 万个文件，约 3 分钟）上一条错误都不报。全量跑时 JavaScript、TypeScript（模板字符串和正则）、CSS（选择器里的引号）报过错，已从名单拿掉；`.json` 里的注释（oxlint、VS Code 的配置）报过错，所以总是允许。`fuzz_lint`。

## 编辑器里的问题（lint 第 1 步，2026-11-30）

问题和折叠块一起算（`fold.c` 的 `ed_an_want`：64 KB 以下当场算，更大的在分析线程上，`analysis.c` 的 `ed_lint` 按行排序，每个文档最多 `ED_PROBLEMS` 256 条），存在 `ed_doc.probs`。构建可见行时按行二分找到这一行的问题（错误和警告；提示和 TODO 只进以后的列表），画在 `paint_editor` 里：问题范围下面一条波浪线（错误色、警告色），行号栏左边一个点（这一行最重的级别）；长度为 0 的（“没结束”）从列开始到行尾，在行尾时一个字宽。悬停时 tooltip 说是什么问题（`ed_problem_text`：括号、没结束、冲突用界面的话，JSON 解析器的原话照原样）；tooltip 锚在这个问题的那一段文字上（这一行、这几列，`paint_editor` 同一套坐标），不锚在整个编辑器上（以前会飘到标签栏上面）。tooltip 的颜色跟主题走（CUI 的 `cui__tooltip_render` 用主题的 FOREGROUND / BACKGROUND，见 `third_party/cui/README.ycode.md`）。F8 / ⇧F8 跳到下一个 / 上一个（`keys.c` 的 `UI_K_NEXT_PROBLEM`、`UI_K_PREV_PROBLEM`，到头绕回），状态栏有问题时多一项“✕ 2 ⚠ 1”。自测 LINT。设置里的开关和问题列表在第 2 步。

## 磁盘上的问题和本机的检查工具（lint 第 2 步，2026-11-30）

- **`RK_PROBLEMS`**（root、路径；BULK 车道，`WATCH_PARENT` 文件变了就重算；`core/fs/checkers.c`）：读文件（2 MB 以内、不是二进制），先跑 ycode 自己的检查，再找这个扩展名第一个装了的检查工具（登录 shell 的 PATH 里）：Python 是 `ruff check --output-format=concise`，没有就 `python3 -I -c`（只 `ast.parse`，不运行文件）；JavaScript 是 `node --check`；Shell 是 `shellcheck -f gcc`，没有就 `bash -n`；Go 是 `gofmt -e -l`。都只解析、不执行项目的代码、不读项目的配置（ruff 的配置是纯数据），所以不需要信任确认；每个 10 秒截止，输出最多 256 KB。工具在某行报了错误时，ycode 自己在同一行的错误不再列出。输出的解析器是纯函数（`yc_checker_parse`：类似 gcc 的 `路径:行:列: 级别: 文字`，Windows 的 `C:` 不会被当成行号；`node --check` 的 “路径:行” 加 “SyntaxError: …”；`bash -n` 的 “: line N: …”；ruff 的语法错误不带 “error:”，按开头的 `SyntaxError` 或 0.15 的 `invalid-syntax:` 认成错误），`fuzz_checkers`。设置 `editor.problemTools` 在 loop 上读好，经资源的 extra 交给线程池（设置不是线程安全的）。
- **编辑器显示哪一份**（`fold.c` 的 `ed_pick_problems`）：文档和磁盘一致时显示 `RK_PROBLEMS`（含工具的），有未保存改动时只显示自己算的；悬停时工具的问题写成“工具名：原话”。设置 `editor.problems`（编辑器页“问题”组）关掉就都不显示。
- **问题列表**：快速打开以 `!` 开头列出当前文件的问题，错误和警告在前，可以按文字过滤，选中跳到那一行那一列。
- **修复问题**：右键菜单的“修复问题”有问题时可用，把“修复 path 里的这些问题：”加每条“- path:行: 文字  `那一行代码`”（最多 20 条，再多写还有几个）追加到这个文件夹的会话的输入框（和“问 agent”找会话的方式一样，没有会话就用草稿），**不发送**。
- 自测 LINTTOOLS（保存过的、语法错误的 Python 文件：ruff 或 python3 的错误、`!` 列表、修复进输入框）。FINDPANES 结束时关掉分出去的窗格，免得后面的场景状态栏读到别的窗格。
- 没做：状态栏的计数点开问题列表（现在用 `!`）。

## 一轮结束后的检查（lint 第 3 步，2026-11-30）

`yc_job_turn_end` 比较这一轮前后两个 checkpoint 时（`jobs.c` 的 `count_turn_file`，线程池上），对每个改过、没删的文件拿到前后两份全文，各跑一遍 ycode 自己的检查（最多 50 个文件、合计 20 秒；超过 2 MB 的不查），之后出现、之前没有的错误和警告就是这一轮带来的：同一个问题按规则和所在行的文字（去掉行首空白）比对，不按行号（行会移动）。TODO 不算。条数是 `yc_review` 的第五个数（`problems`，`yc_review_put` 只在大于 0 时写出，四个数的旧记录照样能读），前 20 条的列表跟在数字那一行后面（`yc_review_list`：`路径 \t 行 \t 规则 \t 级别 \t 细节 \t 那一行代码`，core 不发英文，由 UI 组成文字），存在线程行的 review 列里，随 `EV_SUMMARY` 发出。界面：Git 视图的待验收栏多一段警告色的“N 个新问题”（悬停是列表）和按钮“让 agent 修”（`ui_review_fix`：标题加每条“- 路径:行: 文字  `代码`”追加到这个会话的输入框，不发送）；会话列表的“待验收”标记在有新问题时换成警告色。自测 LINTTURN（mock 的 “broken code” 写一个括号没闭合的 C 文件）。本机工具的检查（第 2 步）没有放进一轮结束后的比较里：工具的问题没有“之前”可比。

## 配置文件、重复定义和提示（lint 第 4 步，2026-12-01）

`syntax/lint_config.c`、`syntax/lint_code.c`（`yc_lint_ex` 的 `flags`；`yc_lint` 等于不带提示）：

- **配置文件**（警告）：JSON 同一对象里的同名键（文件能解析时才查，报在后一个上）；TOML 同一张表里的同名键、`[表]` 定义两次（`[[数组表]]` 可以重复；多行字符串和跨行的数组跳过）；YAML 同一层的同名键（块标量、跨行的引号字符串、流式集合跳过；`---` 开始新文档；`<<` 合并键不算；含 `{{` 或 `{%` 的模板文件不查键，Helm 的分支会故意重复）。**YAML 缩进里的 tab**是错误，只在这一行明显是键或列表项时报（标量的续行里 tab 可以是行内空白）。INI 不查：git config、systemd、php.ini 都靠重复的键和节。
- **同一作用域里定义两次**（警告）：`yc_symbols` 里名字、种类、容器、层级都相同的函数、方法、类型（不含变量：重新赋值是常态）。只对 C、Go、Rust、Python、JS、TS；两者之间任何可能让它们成为“二选一”的东西都让这条放弃：中间有比第一个缩进更少的行（`else`、另一个块的 `}`）、C 的预处理行、装饰器（Python 的 property setter）、`#[cfg]`、以 `;` 结尾的声明（原型、TS 的重载签名）、`get`/`set`；Go 的 `init`；C 只看顶格的（函数里的 `cui_row(...) {` 这类宏块会被符号表当成函数）。
- **提示**（设置“编辑器 > 问题 > 提示”，`editor.problemHints`，默认关；UI 把开关随分析任务带给工作线程，core 经 `RK_PROBLEMS` 的 extra 拿到）：`return`/`break`/`continue`/`throw`/`raise` 开头、在本行结束的语句之后，下一行代码缩进完全相同又不是块尾、`case`、`else`、标签、JS 的函数声明（提升）→“不会执行”；函数里 `let`/`const`/`var`/`local`/`:=`/Python 的 `name =` 声明的名字在整个函数里（注释除外，字符串算：f-string 和模板会用到）只出现一次 →“没用到”，`_` 开头、解构、多名字、用了 `locals()`/`vars()`/`global` 的不报。参数不查。提示画成灰色虚线，行号栏不加点，不算进状态栏的计数，F8 不跳。
- `symbols.c`、`scopes.c` 从 UI 的列表挪进了 core 的列表（`YC_SYNTAX_CORE`），core 的 `RK_PROBLEMS` 和一轮结束后的检查也跑这些规则；一轮结束后的检查不带提示。
- 门槛（`test_lint`）：错误级仍然零误报（加了 YAML 的 tab），**ycode 自己代码上的第 4 步警告也必须为零**；`YCODE_LINT_HINTS=1` 时把已知代码上的提示打印出来看（不判）。`fuzz_lint` 的首字节多了 TOML、YAML、JS、TS 和“带提示”位。

## 相对引用、Markdown 链接、块内重命名和词补全（lint 第 5 步，2026-12-01）

- `syntax/lint_refs.c`（纯）：`yc_lint_refs` 找出文件按相对路径指向的东西：C 系的 `#include "./x"`、`"../x"`（普通的 `"x.h"` 靠 `-I` 找，不知道，不查）；JS/TS 的 `from`、`import(`、`require(` 后面以 `./`、`../` 开头的字符串；Python 的 `from .mod import`（`from . import x` 不查：x 可能是名字）；Markdown 的 `[文字](路径)`、`![图](路径)`、`[id]: 路径`（代码块和代码段里的不算，带协议的、绝对路径不算）。同一文件里的 `#锚点` 在 `yc_lint` 里直接判：没有对应的标题（ATX、setext）或 `id=`/`name=` →“没有对应的标题”（警告）。锚点宽松比较：只留 ASCII 字母数字（小写）和非 ASCII 字节，去掉常见的中文标点，`%xx` 先解码，`-1`、`-2` 结尾的当作重复标题。
- `core/fs/refs.c`（`yc_check_refs`，只在工作线程上）：在磁盘上找：include 原样；import 试扩展名（`.ts .tsx .d.ts .js .jsx .mjs .cjs .mts .cts .json .vue .svelte`）、`/index.*`、TypeScript ESM 的 `./x.js` → `x.ts`，去掉 `?raw` 这类后缀；Python 按点往上走，试 `.py`、`.pyi`、`/__init__.py`、目录（命名空间包）；Markdown 链接去掉 `#` 和 `?`、`%xx` 解码后看文件在不在，在而且是 `.md` 又带锚点时读它（每个文件最多读 20 个）看有没有那个标题。找不到 →“X 不存在”（警告）。`RK_PROBLEMS` 和一轮结束后的检查都跑它；一轮结束后的检查对旧文本也跑一遍，只报这一轮新弄坏的。
- **块内重命名**（F2，`UI_K_RENAME`，`editor/complete.c`）：光标下的名字在包住它的最内层代码块里的每一处用法（`yc_usage_occurrences` + `yc_usages`）都选中成多光标，接着打字就一起改。顶层的名字不做（别的文件可能用它）。
- **词补全**（设置“编辑器 > 显示 > 补全单词”，`editor.wordComplete`，默认关）：光标在行尾、前面是 2 个字符以上的词时，本文件里以它开头、更长的词里出现次数最多的那个，剩下的部分以暗色画在光标后；Tab 接受，Esc 收起（光标动了再出现）。词表随分析一起算（`ED_WANT_WORDS`，大文件在分析线程上），每个文档最多 2 万个不同的词。只在行尾显示，不盖住后面的字。
- 测试：`test_lint` 的 step5（找引用、锚点、CRLF、在临时目录里的磁盘查找），**ycode 自己 `docs/` 里的相对链接和锚点必须全部找得到**（353 条）；`fuzz_lint` 加了 Markdown 和 `yc_lint_refs`、`yc_md_has_anchor`（跑出过一次空的末行越界，已修）；自测 RENAME（截图 `rename`）。

## CSV 和 TSV 显示成表格（F14，2026-12-01）

- `.csv`、`.tsv` 和 Markdown 一样有“源码 / 分屏 / 预览”三种模式，预览是表格：`src/text/csv.c`（纯函数，`test_csv`、`fuzz_csv`）按 RFC 4180 的常见写法找出每一行的起点（引号里的分隔符、换行、`""`）、取一格（去掉引号）。第一行是表头，固定在上面；其余行用 `cui_virtual_list` 只构建看得见的（行高 26）；列宽按前 200 行量出来，限制在 48–320，最多显示 48 列、每格前 64 字节；表比视图宽时自己横向滚动。行在 UI 线程上建索引（最多 20 万行，超过的说明“只显示前 N 行”），所以只对 2 MB 以内的文件做表格，更大的提示看源码。自测 CSVTABLE（500 行、带引号里有逗号和换行的一格，截图 `csv`）。

## Markdown 里的网络图片（F10 的一半，2026-12-01）

- 设置“文件 > 网络图片”（`files.networkImages`，**默认关**）：关着时 `https://` 的图片显示它的文字和“设置里关闭了网络图片”，不发任何请求；打开后预览经资源 `RK_NETIMAGE`（core 在 NET 车道用 `curl` 取：只认 https，跳转也只能是 https、最多 3 次，10 MB、30 秒，失败显示“图片取不下来”）取回，再和本地图片一样解码、按需要的宽度缩小（`image_blob`，`RK_IMAGE` 共用）。`http://`、`data:` 和别的协议照旧显示文字。`YCODE_CURL_CMD` 换掉 curl（`tests/fake_curl.sh`，测试不上网）。自测 NETIMAGE（截图 `net-image`）。
- **行内的图片还没做**：要 CUI 的行内排版支持固定尺寸的内联块，单独一项改 CUI，留着。

## 文字中间的图片（F10 的另一半，2026-12-02）

段落、标题、列表、表格里夹在文字中间的图片（徽章、句子里的小图标）：`mdpreview.c` 的 `md_inline_picture` 交给 CUI 的 `cui_markdown_opts.inline_image`。路径照单独成段的图片解析（`yc_path_resolve`；网络图片同样受设置的开关管），资源同样是 `RK_IMAGE` / `RK_NETIMAGE`，要 512 像素那一档；解码好之前、失败、开关关着时都显示原来的替代文字（不出骨架：一行里的空位比文字更乱），好了下一帧换成图。CUI 把它缩到行高以内（按比例）、不超过行宽，当作一个词换行。SVG 徽章不是 PNG/JPEG，照旧是文字。自测 MDIMAGE 加了一句带图的话（`inline=1`，截图 `md-pictures`）。

## 图片预览由 core 解码（U19 的一半，2026-12-01）

- 文件标签和文件面板里的图片预览不再在 UI 线程上 `cui_image_load`，改用图片缓存的 `ui_picture_use`（`RK_IMAGE`，core 在 IO 车道解码、长边最多 2048），等待时出骨架，读不了时显示原因；`check-deps.sh` 里 `views/files.c` 的 R1 例外去掉了。自测 IMGPREVIEW（截图 `image-preview`）。
- 剪贴板图片的读取和 TIFF 转 PNG 还在 UI 线程（AppKit 的读取必须在主线程，转码可以挪），没做。
