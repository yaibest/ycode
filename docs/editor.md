# 编辑器、文档、差异、Markdown 预览

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 大文件和停放的文档

- 大文件：超过 1MB 的文本文件，core 只回 `FILE_LARGE`，不读内容；编辑器在自己的线程（`uv_thread`）里打开，期间显示转圈。不超过 64MB 的读进内存，可以编辑，磁盘上被原地改写也碰不到打开的文本；更大的只读，用 mmap 映射，磁盘上改动后重新打开（原地截断时，在重新打开之前读到被截掉的部分仍可能 SIGBUS）。1.3 GB、1677 万行的文件冷启动约 2 秒，不卡界面。超过 2MB 的文件不算代码块，所以没有折叠和粘滞行。
- **不是文本的文件**（第 32 批 C3，2026-12-28；`files.c` 的 `bytes_view`）：以前只说一句“二进制文件”，现在显示大小和十六进制（YKit 的 `kit_hex`：偏移、字节、对应的文字；点、拖、方向键选中，Cmd/Ctrl+C 复制成十六进制，加 Shift 复制成文字；只看不改）。数据是资源 `RK_FILEBYTES`（IO 车道，父文件夹变了就重算）：只读开头的 `YC_FILEBYTES_MAX` 1 MB，更大的写明只显示开头多少。和大文本文件给手机的开头（`RK_FILEHEAD`）共用读文件的一段（`core/fs/files.c` 的 `file_start`）。自测 HEXVIEW。

## （续）

- 停放的文档：窗格换文件或关闭时，文档"停放"在内存里（`editor.c` 的 `put_away` / `take_parked`，按放入顺序，最多 32 个）：有未保存改动的一定留下，干净的不超过 8 MB 也留下（满了先关最早的干净文档）。再打开那个文件时连同撤销记录、光标、滚动位置当帧就回来，停放期间磁盘上有了新版本（`RK_FILE` 的版本和停放时记下的不同）就合并进去；文件的副本还没到时编辑器照常显示停放的文档（`kit_editor_has`），所以切换标签不会空一帧。关闭标签也不会丢未保存的改动。备份（设计 14 节）：每 2 秒把有未保存改动的文档发给 core（`CMD_BACKUP_SAVE`），core 存到数据目录的 `backups/`（`core/fs/backup.c`，先写临时文件再改名）；编辑器从磁盘打开文档时取一次 `RK_BACKUP`，和磁盘不同就当成一次编辑放进去（显示未保存，撤销回到磁盘的版本），和磁盘相同就删掉它。备份的第一行还记着做备份时磁盘内容的哈希（`park.c` 的 `base_hash`，32 位 FNV-1a，经 `CMD_BACKUP_SAVE` 的 i1 传给 core，写成 “文件夹 \t 路径 \t 8 位十六进制”；2026-12-12 起）。恢复时磁盘内容的哈希对不上，说明文件在备份之后被改过（比如 agent 在 ycode 关着时改了它）：照样恢复，但不悄悄盖掉，编辑器上方出提示条“已恢复上次未保存的修改，但文件在那之后在磁盘上被改过”，可以选“使用磁盘上的版本”或“保留我的”。没有哈希的旧备份按时间判断：磁盘上的文件比备份新就同样出提示条。提示条没处理时再做的备份故意记一个对不上的哈希，再次崩溃后还会提示；“保留我的”之后按新的磁盘内容重新备份。自测 BACKUP=moved（`tests/run.sh` 里带哈希和不带哈希各一次，截图 `backup-moved`）。保存、撤销回磁盘的内容、或干净地关闭文档都会删掉备份；崩溃和带着未保存改动退出都会留下它。

## 编辑器

- 编辑器的右键菜单（照 Winc 的分组）：转到定义、查找用法｜添加书签、删除书签、书签列表（⌘F3）｜格式化文档（⇧⌥F）、修复问题（还没有诊断，灰掉）｜剪切、复制、粘贴、复制引用（`path:10-12`，⇧⌥⌘C）｜“Ask the agent about this”（把选区带着路径和行号放进线程的输入框：文件所属的线程，否则选中的线程，否则项目最新的线程）、注释。没有选区时剪切、复制作用于整行。
- 书签（`text/bookmarks.c`，翻译自 Winc）：F3 切换，行号栏左侧有标记，⌘F3 在快速打开里列出（以 "*" 开头）；`yb_text_listen` 让书签跟着每次编辑（撤销也算）移动，删掉的行带走书签；关闭文件后在本次运行内保留。
- 格式化（`core/fs/format.c`、`formatters.c`）：按扩展名找本机装的格式化工具（clang-format、rustfmt、gofmt、ruff/black、prettier（项目自己的 `node_modules/.bin` 优先）、shfmt、zig fmt、stylua、swift-format、taplo），文本从数据目录的临时文件经 stdin 传入（`yb_run_stdin`），并告诉它文件的真实路径，所以项目的配置照样生效，项目里不写临时文件；结果作为一次编辑放进去，格式化期间改过文本就丢弃结果。
- 查找条的“只显示匹配的行”：开着时行只剩有匹配的那些（`row_of` / `line_of_row` 外加一层，折叠暂时不起作用），关掉或关闭查找条就恢复。
- 选区照 Winc：每行一块，相邻行的块相连，只有露在外面的角是圆角；选区里的空格画成点。
- 编辑器：多光标（⌥⌘↑↓、⌥ 点击、⌘D）、括号匹配、⌘/ 注释、粘滞行和折叠（`syntax/scopes.c`，⌥⌘[ / ⌥⌘]；折叠和展开有 160 ms 的动画：块下面的内容从首行后面滑上去，结束时才真正折叠，展开反过来；动画位移按实际可见行数算，嵌套折叠不会多滑；滚动到底部附近折叠时记录临时底部余量 `sy_slack` 锚住当前行、不让整屏突然往下掉，向上滚动或重新展开时余量自然收回）、光标滑动（设置菜单里的 Caret movement，默认关，同 Winc；只在主动移动时滑：方向键、点击、跳转，打字、删除、粘贴、撤销带来的移动直接到位（按 history 版本判断），否则光标落后于文字、前后跳）。行号栏的顺序是 行号 | 改动标记 | 折叠箭头 | 正文；行号栏和折叠块上是普通箭头指针，正文上是 I 形。滚动：最多滚到最后一行贴着底边（2026-11-29 起不再能把最后一行滚到顶上）；长行可以左右滚动（触控板横向、⇧ 加滚轮、底部的横向滚动条、光标移出视图时跟过去、拖选到左右边缘），范围是这个文档里画过的最宽的一行（只量画出来的行，不扫全文；一行最多画 `MAX_DRAWN` 2048 字节，再往后不画也滚不到）；正文在行号栏处裁掉，粘滞行一起横移。自测 HSCROLL。
- 差异标签：默认左右双列（左 HEAD 或 turn 之前，右工作区），CUI 的 `cui_diff_view` split 模式，窄于 560 时自动退成单列；工具栏有路径、第几处改动、打开文件、上一处 / 下一处、上一个 / 下一个文件、双列 / 单列切换。

## Markdown 预览和图

- Markdown 文件的标签打开时是源码、分栏还是预览，按设置“Markdown 打开方式”（`PREF_MD_MODE`，`files.markdownOpens`，默认源码；编辑器页的“打开”一节）：新标签（`tabs.c` 的 `first_mode`）和启动时恢复的标签都用它，标签栏上的三个按钮照旧能切换。CSV 不受影响。
- Markdown 预览（`mdpreview.c`）：正文最宽 880、居中；左侧大纲指示条，停留 200 ms 展开标题列表（160 ms），点击滚到标题并闪一下，图钉钉在正文左侧。文字取编辑器的当前文本（`kit_editor_live_text`：按 history 版本拼成一块，没保存的修改也在），没有文档时才用文件的副本；分区按版本算一次，不每帧哈希。只开着预览时编辑器不构建，`doc_sync` 不跑，所以预览取文字前先让编辑器手里的这份文档跟上磁盘（`kit_editor_follow_disk`，和编辑器里一样合并或标为冲突），冲突的提示条也画在预览上方（`kit_editor_disk_bar`）；以前这时磁盘上的改动进不来，预览一直停在旧文字（2026-12-12，自测 MDSPLIT 的 `preview_disk`）。分栏时和源码同步滚动：锚点是 CUI 报告的顶层块（`cui_markdown_blocks`：块的首字节和上一帧的位置），块之间按行插值；谁被人动了谁带头（预览被滚动后 0.3 s 内带头，连它的滑动一起跟），另一边无动画地跟上，跟上的结果下一帧当作新的基准，不回头带对方（自测 MDSYNC、MDSPLIT）。图片：单独成段的图片（CUI 的 `cui_markdown_opts.image`）按 Markdown 文件所在目录解析路径（`base/util.c` 的 `yb_path_resolve`：%xx、?#、`.`/`..`，出了文件夹、URL、data: 不显示，照旧是替代文字），资源 `RK_IMAGE`（core 在 IO 车道读文件（最多 20 MB）、用 `media/image.c` 解码 PNG/JPEG、按需要的像素缩到 512/1024/2048，发 RGBA），UI 的 `look/pictures.c` 做成纹理后把像素从注册表拿走（`ui_res_take`），最多 64 张、96 MB，按最近使用淘汰；按文件里的像素当点数显示，不超过正文宽；等的时候是骨架，失败显示替代文字和原因（自测 MDIMAGE，`fuzz_image`）。行内的图片见下面“文字中间的图片”。```mermaid 的常用种类都画成图：flowchart / graph、sequenceDiagram、classDiagram、stateDiagram(-v2)、erDiagram、gantt、pie、journey、timeline、gitGraph、mindmap（`diagram/` 解析排版成场景，`views/diagram.c` 画在一张画布上：颜色是角色，取主题的，半透明的底下先垫一层不透明的；按源码缓存 32 个紧凑的场景；比正文宽时缩小到 0.6，再宽就横向滚动），预览和对话的代码块都走它（CUI 的 `cui_code_block_fn` 返回 false 时用 CUI 自己的代码块）；别的种类（quadrantChart、xychart、sankey 等）和解析不出来的照旧显示代码（单元测试 `test_mermaid`，自测 MDMINDMAP 和 `tests/unit/data/mermaid/all.md` 的十一种，`fuzz_mermaid`、`fuzz_mindmap`）。

## 语法高亮

- 语法高亮（见上表）。Winc 的词法器有两处已知怪癖，照原样保留以和 Winc 显示一致：token 偶尔乱序，插值在行内没闭合时只推算状态和完整切分的结果不同（见 `tests/fuzz/fuzz_syntax.c` 的注释）。

## 按 token 配色、用户的语言文件（Y1–Y6，2026-12-08）

设计在 `docs/design/editor/custom-syntax.md`；写语言文件的人看 `docs/language-files.md`（每个字段的效果、例子、排查）。

- **按 token 配色**（Y1）：主题文件可以写 `"tokens": { "variable": "#…", "tag": "#…" }`，名字是词法器 21 种 token 的名字（`theme.h` 的 `KIT_TOKEN_COLORS`，顺序同 `yb_tok_kind`），没写的回落到 `syntax` 的 9 个槽（`kit_palette_build` 算出 `kit_palette.tok[]`，映射同 Winc 的 `Palette::token`）。编辑器（`token_color`）和 CUI 的着色（`syncolor.c`）都取 `tok[]`。CUI 的 `cui_syntax_kind` 在原来 10 种后面加了 12 种细分（`CUI_SYNTAX_BUILTIN` … `WARNING`，`cui_theme.syntax[CUI_SYNTAX_SLOTS]`，没设色的取它细分的那种的颜色），ycode 的 21 种 token 一种对一种。唯一看得见的变化：预览、diff、代码块里的 warning（日志的 WARN）从数字色改成警告色，和编辑器一致。
- **语言文件**（Y2）：数据目录 `syntaxes/*.json`，一个文件一种语言，字段就是 `yb_language` 的成员名（`syntax/langfile.c` 开头有例子和全部规则）。三种写法：只改文件关联（`{"id":"html","merge":true,"extensions":["+","tpl"]}`）、`merge` 修改内置语言（id 不变，lint、大纲照常）、用 `base` 继承内置语言写新语言（不写 base 就从纯文本起步；新语言不继承 base 的扩展名和文件名）。列表默认整个替换，第一项 `"+"` 追加、`"-"` 删除。和 Embedded、Markdown 相关的字段（`markdown`、`markup`、`script_tags`、`stylesheet`、`block_scalars`、`percent_literals`）只能继承。未知字段、空的分隔符、字母做转义字符、超过 24 个字符或带空格的关键字都直接报错，不留给词法器。允许注释和末尾逗号。`ignore_case` 的语言关键字在加载时转小写。
- **语言集**（Y3，`syntax/syntax.h` 的 `yb_syn_set`）：一块 chunk 链里放下内置语言的副本（各自的 `set` 指回这个集合）、用户的语言和全部字符串，一次释放。识别文件名、`#!`、代码块语言时先查用户的（新的和修改过的，按文件名顺序），再按内置顺序查。被修改的内置语言替换原下标，新语言从 67 往后排，总数上限 255（代码块状态里存的是下标）。词法器的代码块和内嵌语言从 `L->set` 取，所以用户集合里的 Markdown 认得用户的语言。原来的 `yb_syn_find` / `yb_syn_detect` 等照旧是内置集合，差分测试走它，仍和 Winc 零差异。
- **两边各建一份**（Y4）：core 读文件（`core/fs/syntaxes.c`，`RK_SYNTAXES`，格式同 `RK_THEMES`：最多 64 个、每个 64 KB），启动时建文件夹并监视，变了就让资源出新版本，同时在 BULK 车道重建 core 自己的集合（问题检查、搜索里的转到定义、一轮结束的检查用）。UI 一直订阅（`look/usersyntax.c`），在自己的线程上建集合，下一帧换上：每个打开和停放的文档按文件名和第一行重新找语言、重建 highlighter、清掉块和大纲让分析线程重算，定义卡片的语言按 id 重找；代码块缓存的键、文件预览的颜色都带集合版本，换集合后重新着色。设置的编辑器页“你的语言”列出每个文件的结果（加载了、修改了内置的、或出错原因，原因是 `YC_SYNF_*` 码由 UI 翻译），带“打开文件夹”和“新建语言”（`CMD_SYNTAX`：`YC_SYNTAX_NEW` 写一个带注释的示例、`YC_SYNTAX_REVEAL`）。第一帧不等它：没到之前用内置集合。
- **借来的指针**（Y5）：用集合里语言的线程持有集合。core：`yc_core_syn_hold` / `yc_core_syn_drop`（`syntaxes.c`，互斥锁只护当前集合和退役集合的计数），问题检查、搜索、一轮的检查各自取放。UI：`ui_syn_hold` / `ui_syn_drop`（`syncolor.c`），分析线程的任务提交时持有、做完或被顶掉时放下，大 diff 的着色线程同样。换集合时旧的立刻进退役表并替 UI 线程多持有一次，文档都换完才放下，最后一个持有者放下时释放。退役表满（4 个）时新集合等下一帧（UI）或不接（core，记日志和计数）。`RK_STATS` 有一行 `syntaxes`：建了几次、用户语言数、失败的文件数、退役数、等待次数。
- 测试：`test_synlang`（新语言、`merge`、`+` / `-`、忽略大小写、代码块、每种错误码）；`fuzz_synlang`（偶数首字节：任意文件；奇数首字节：从字节拼出各种开关、分隔符、枚举的组合，让词法器遇到内置语言没有的组合；再在同一集合的 Markdown 代码块里跑一遍）；自测 `SYNTAXES`（新语言着色、坏文件说原因、保存即生效、删掉回到纯文本、旧集合全部释放；截图 `syntaxes`）。

- **停放区满时不丢改动**（A3，2026-11-30）：停放区最多 32 个文档、文本合计 256 MB（`PARK_BYTES_MAX`）；放不下时先挤掉最旧的干净文档，全是有改动的就挤掉最旧的一个，挤之前把全文写进它的备份（`evict_doc` 发带全文的 `CMD_BACKUP_SAVE`，并且不删备份），下次打开这个文件时照常从备份恢复。写完备份还要忘掉窗口里那份 `RK_BACKUP`：打开时问的“有没有备份”可能还没看就换走了，留着的是写备份之前的“没有”，再打开会照它当成没有（2026-12-28 修）。自测 PARKFULL 用 `kit_editor_test_park_max(2)` 把上限改小，并让 core 晚 0.3 秒回答（`YCODE_TEST_BACKUP_SLOW_MS`）。

- **原子写**（A6，2026-11-30）：保存和全局替换都走 `yb_fs_write_atomic`（`os/fs.c`）：`realpath` 找到真实文件，临时文件建在它旁边，`fsync` 后改名替换，权限位照旧；符号链接保存后还是链接，指向的文件内容变了。

## 编辑器在 YKit 里（第 18 批第 4.5 步，2026-12-20）

编辑器的引擎搬进了 YKit（`third_party/ykit/src/editor/`，目标 `ykit_editor`，接口 `ykit/editor.h`，名字 `kit_editor_*`）：`editor.c`（文本、光标、选区、撤销、保存、每帧）、`find.c`、`fold.c`、`typing.c`、`complete.c`、`suggest.c`、`analysis.c`，加上 `ops.c`（粘贴、复制引用、书签、`dirty`、停放区的数组）和 `host.c`。它要程序给的东西都在 `kit_editor_host`（`ykit/editor_host.h`）里：文字（按 Fluent 的名字，如 `"editor-find"`，带变量）、命令对应的快捷键和设置、代码字体、语言集、项目的数据（文件索引、目录列表、检查器的问题、git 的标记，都只借用这一帧）、保存、翻译、跳转、提示，以及程序自己的那几块（链接、blame、格式化、问 agent、备份、停放）。

ycode 留下的是和 core 打交道、和会话打交道的部分：`edhost.c`（把上面这些接到 ycode 的资源、`TR`、`keys.c`、`settings` 上，并提供窗格的视图 `ui_editor_view` / `ui_editor_view_idle`，它们调 `kit_editor_view`）、`park.c`（文档的读取、跟随磁盘、备份、停放）、`edmenu.c`（格式化、问 agent、把问题交给 agent）、`links.c`、`blame.c`、`nav.c`、`mdpreview.c`。这几个文件包含 `ui/editor/editor_internal.h`，它带进 YKit 的 `ykit/editor_internal.h`（`ed_doc`、`D`），所以能直接操作文档。

文字的名字按地址缓存成 id（`edhost.c` 的 `word_id`，256 格），每帧不重新查表。验证：`tools/scene-shots.sh tools/kit.scenes`，`KITSHOTS` 加了编辑器的四张图（代码和行号、选区和查找条、折叠、补全列表），搬之前和之后在 1400x900 和 900x700 下逐字节一致；为此光标在这两种截图里不闪（`kit_editor_host.steady`）。

## `editor.c` 拆开（S1，2026-11-30）

行为不变的拆分：`editor.c`（文本、光标、选区、撤销、保存、每帧）、`find.c`（查找条、命中、替换）、`fold.c`（块、折叠和动画、行和过滤）、`park.c`（文档的打开，含大文件的读取线程、停放、关闭、备份、磁盘上的变化；R1 的例外登记从 `editor.c` 改到这里）、`edmenu.c`（右键菜单的动作）。共用的东西在 `editor_internal.h`：`ed_doc`、`D`（当前窗格的文档）、查找状态 `FD`（类型 `ed_fd_state`）、停放区和各文件互相调用的函数。拆分是脚本做的（按段落的标记切开，跨文件用到的 static 去掉 static、原型放进头文件），名字没改。函数内 static 的缓存收进 `ed_doc`、`FD` 改成每个文档一份，留到 U12 跟分析线程一起做。

## 文档分析线程（U12 第一部分，2026-11-30）

`src/ui/editor/analysis.c`：编辑器自己的一个线程，按文档的快照算折叠块和符号（大纲），不碰 CUI。任务是一块 blob（交出去后 UI 线程不再碰），带文档的 id（`ed_doc.uid`，打开时分配）和历史版本；同一文档排队中的旧任务被新的替换（标志合并），队列 8 个、满了丢最旧的；结果 16 个、满了丢最旧的；共享的只有这两个列表和一个锁（`an_lock`），持锁期间不调别的、不分配。UI 每帧在 `refresh_blocks` / `kit_editor_symbols` 里取结果（`ed_an_collect`），版本对不上或文档没了就丢。64 KB 以下的文本照旧在 UI 线程上当场算；更大的在文本停止变化 300 ms 后提交（第一次打开时立即），期间显示上一版的块和符号。块只算 2 MB 以内、符号 4 MB 以内（和以前一样）。符号原来是函数里 static 的一份缓存，两个窗格互相覆盖，现在每个文档一份（`ed_doc.syms`）。`yb_symbols` 的正则在线程启动前在 UI 线程上编译一次（`compile_once` 不是线程安全的）。`type-src`（1.5 MB 的 C 文件）每帧 p95 2.71 → 0.45 ms，最慢一帧 9.73 → 1.38 ms；UI 线程上分析部分最长 2.55 → 0.40 ms（只剩复制快照）。查找和备份还没接进来。

## 每个文档自己的查找状态（U12 第二部分，2026-11-30）

查找条的状态（`ed_fd_state`：开没开、查找词、开关、命中）从一个全局的 `FD` 改成每个文档一份（`ed_doc.fd`，`FD` 是 `D.fd` 的宏）。两个窗格显示两个文件、查找条都开着时，原来每帧互相把对方的缓存作废、各重搜一遍（自测 FINDPANES 在共享状态下 1.5 s 里重搜 36 次），现在搜过一次就不再搜（`ed_find_runs` 计数为 0）。行为上的变化：窗格换到另一个文件时，查找条跟着文档走（换回原来的文件时它还在），不再停在新文件上。查找本身后来进了分析线程（见下面第三部分）；备份还在 UI 线程上。

## 大文本的查找进分析线程（U12 第三部分，2026-12-02）

先量：新基准 `typefind`（`tests/bench.sh typefind`：9 MB 的 `sqlite3.c`，查找条开着“sqlite3”，每帧打一个字）p95 8.88 ms、中位 7.1 ms，超出 4 ms 的预算；原因是查找条每帧调 `find_update`，文本一变就整篇复制再搜一遍（`typefind-searches` 300 帧 301 次）。现在：查找条和编辑器每帧调 `find_update_frame`（`find.c`）：64 KB 以下照旧当场搜；更大的把快照和编好的模式（`yb_search_pat`，交出去后 UI 线程不碰；`text/` 的查找和正则没有静态状态）作为一个任务交给分析线程（`analysis.c` 的 `ed_an_find`：和折叠块的任务分开排，同一文档排队中的旧查找被替换，队列满时丢最旧的）。新的查找词或开关立即提交；文本改动后等 `FIND_SETTLE`（150 ms）不再变化才提交，期间显示原来的命中（超出文本末尾的去掉）。结果在 `ed_an_collect` 里交给文档：只认这个文档最近一次提交（`fd.pend_gen`），文本在这期间又变了也先收下，停手后再搜一次。查找条自己的动作（下一个、替换、全部替换）和测试钩子仍用同步的 `find_update`（拿准确的位置，一次点击一次）。结果：`typefind` p95 1.42 ms、中位 0.30 ms，打字期间 UI 线程不搜（`typefind-searches` 1，是打开时那一次）。自测 FINDBIG（5000 行各有一个 needle 的 140 KB 文件：线程算回 5000；打一个后停手算回 5001；两次都在线程上）。备份（每 2 秒整篇复制比较）还在 UI 线程：`type`（9 MB）p95 1.23 ms 在预算内，但最慢一帧 5.13 ms（300 帧里有两次备份），单帧超过 4 ms，p95 的预算没破，所以暂不动；要动就照查找的做法交给分析线程。

## 文件内检查（lint 第 1 步的核心，2026-11-30）

`third_party/ybase/src/syntax/lint.c` 的 `yb_lint`（纯函数）：括号不配对（词法器的 string、escape、comment token 盖住的不算代码；第一处对不上的就是唯一的问题，不连锁；C 的 `#if/#elif/#else` 每个分支从 `#if` 时的栈开始，各分支结束时不一样就整个文件放弃这条规则）、文件末尾还开着的字符串或块注释（报在它开始的那一行）、合并冲突标记（`<<<<<<<`、单独一行的 `=======`、`>>>>>>>` 依次出现才算，Markdown 的标题下划线不算）、JSON 语法（yyjson 的错误和位置；所有 `.json` 都允许注释和尾逗号，只查 `.json`/`.jsonc`，不查 `.ndjson`）、注释里的 TODO / FIXME（信息级，只进列表）。超过 2 MB 不查；一行超过词法器读的长度时括号和“末尾还开着”两条放弃。括号和“末尾还开着”只对信得过的语言：C、C++、Rust、Go、Java、C#、Kotlin、Swift、Dart、Scala、Lua、Zig。**零误报门槛**（`test_lint`）：每次查 ycode 的 `src/` 和词法器的样例（约 480 个文件，ASan 构建约 25 s，和字节数成正比，约 3 ms/KB）；`YCODE_LINT_GATE=all` 再查不是 ycode 的代码：`sqlite3.c`（按顶层的 `}` 切成 2 MB 以内的几段，约 30 s）、Winc 的源码、`sources/` 下几个项目的全部文件（6.5 万个，约 3 分钟）。这些上一条错误都不报。**改 `lint.c` 或词法器时跑一次 `YCODE_LINT_GATE=all YCODE_UNIT_ONLY=lint build/ycode_unit`**（2026-12-16 起平时不跑：原来每次单元测试里它占 111 s / 130 s）。全量跑时 JavaScript、TypeScript（模板字符串和正则）、CSS（选择器里的引号）报过错，已从名单拿掉；`.json` 里的注释（不少工具的配置文件带注释）报过错，所以总是允许。`fuzz_lint`。

## 编辑器里的问题（lint 第 1 步，2026-11-30）

问题和折叠块一起算（`fold.c` 的 `ed_an_want`：64 KB 以下当场算，更大的在分析线程上，`analysis.c` 的 `ed_lint` 按行排序，每个文档最多 `ED_PROBLEMS` 256 条），存在 `ed_doc.probs`。构建可见行时按行二分找到这一行的问题（错误和警告；提示和 TODO 只进以后的列表），画在 `paint_editor` 里：问题范围下面一条波浪线（错误色、警告色），行号栏左边一个点（这一行最重的级别）；长度为 0 的（“没结束”）从列开始到行尾，在行尾时一个字宽。悬停在问题上时弹出一张悬浮卡（`problem_card`，`editor.c`）：标题行是级别（错误、警告、提示）和工具名（`ruff · E401` 这样），边框用错误色或警告色，正文是 `ed_problem_text` 的话（括号、没结束、冲突用界面的话，JSON 解析器的原话照原样）且可以选中，右上角一个复制按钮（复制“工具: 话”）。卡片锚在这个问题的那一段文字上（`problem_span`：这一行、这几列，和 `paint_editor` 同一套坐标），在它下面打开；指针在锚点或卡片上它就一直在，离开两者约 0.25 s 后关闭（CUI 的 `cui_popover_opts.hover`）。问题是拷贝存的（`hover_pr`），lint 换了问题列表卡片的内容不变。卡片颜色跟主题走。自测 LINTCARD（打开、离开后关闭、截图 `lint-card`）。F8 / ⇧F8 跳到下一个 / 上一个（`keys.c` 的 `UI_K_NEXT_PROBLEM`、`UI_K_PREV_PROBLEM`，到头绕回），状态栏有问题时多一项“✕ 2 ⚠ 1”。自测 LINT。设置里的开关和问题列表在第 2 步。

## 磁盘上的问题和本机的检查工具（lint 第 2 步，2026-11-30）

- **`RK_PROBLEMS`**（root、路径；BULK 车道，`WATCH_PARENT` 文件变了就重算；`core/fs/checkers.c`）：读文件（2 MB 以内、不是二进制），先跑 ycode 自己的检查，再找这个扩展名第一个装了的检查工具（登录 shell 的 PATH 里）：Python 是 `ruff check --output-format=concise`，没有就 `python3 -I -c`（只 `ast.parse`，不运行文件）；JavaScript 是 `node --check`；Shell 是 `shellcheck -f gcc`，没有就 `bash -n`；Go 是 `gofmt -e -l`。都只解析、不执行项目的代码、不读项目的配置（ruff 的配置是纯数据），所以不需要信任确认；每个 10 秒截止，输出最多 256 KB。工具在某行报了错误时，ycode 自己在同一行的错误不再列出。输出的解析器是纯函数（`yc_checker_parse`：类似 gcc 的 `路径:行:列: 级别: 文字`，Windows 的 `C:` 不会被当成行号；`node --check` 的 “路径:行” 加 “SyntaxError: …”；`bash -n` 的 “: line N: …”；ruff 的语法错误不带 “error:”，按开头的 `SyntaxError` 或 0.15 的 `invalid-syntax:` 认成错误），`fuzz_checkers`。设置 `editor.problemTools` 在 loop 上读好，经资源的 extra 交给线程池（设置不是线程安全的）。
- **编辑器显示哪一份**（`fold.c` 的 `ed_problems`）：文档和磁盘一致时显示 `RK_PROBLEMS`（含工具的），有未保存改动时只显示自己算的；悬停时工具的问题写成“工具名：原话”。设置 `editor.problems`（编辑器页“问题”组）关掉就都不显示。`ed_problems` 每次用时现取，不存进 `ed_doc`：两个来源都会在指针底下被释放，`D.probs` 在下一次收分析结果时（`ed_an_collect`，任何窗格的构建、查找栏、`kit_editor_symbols` 都会收），`RK_PROBLEMS` 的数据在下一个版本 drain 进来时。以前在编辑器构建时把它存成 `D.sp`，状态栏在同一帧稍后读到已释放的数组闪退（2026-12-03）；自测 LINT 的 `after_free` 复现这一步（改一下、取符号、再读状态栏）。同一处的另外两个缓存（状态栏的行尾和缩进、`matching_bracket`）以前只按 `yb_text *` 地址判断是不是同一份文本，关掉的文件的地址会被下一个文件复用，现在一起比文档的 `uid`。
- **问题列表**：快速打开以 `!` 开头列出当前文件的问题，错误和警告在前，可以按文字过滤，选中跳到那一行那一列。
- **修复问题**：右键菜单的“修复问题”有问题时可用，把“修复 path 里的这些问题：”加每条“- path:行: 文字  `那一行代码`”（最多 20 条，再多写还有几个）追加到这个文件夹的会话的输入框（和“问 agent”找会话的方式一样，没有会话就用草稿），**不发送**。
- 自测 LINTTOOLS（保存过的、语法错误的 Python 文件：ruff 或 python3 的错误、`!` 列表、修复进输入框）。FINDPANES 结束时关掉分出去的窗格，免得后面的场景状态栏读到别的窗格。
- 没做：状态栏的计数点开问题列表（现在用 `!`）。

## 一轮结束后的检查（lint 第 3 步，2026-11-30）

`yc_job_turn_end` 比较这一轮前后两个 checkpoint 时（`jobs.c` 的 `count_turn_file`，线程池上），对每个改过、没删的文件拿到前后两份全文，留下拷贝（最多 50 个文件、合计 16 MB；超过 2 MB 的不查），checkpoint 和计数做完后交给 BULK 车道上的另一个任务各跑一遍 ycode 自己的检查（合计 20 秒；2026-12-04 起，V4：原来在同一个 git 任务里，这个仓库的下一个 checkpoint 要等它），查完才设待验收（退出时没查完的只设计数），之后出现、之前没有的错误和警告就是这一轮带来的：同一个问题按规则和所在行的文字（去掉行首空白）比对，不按行号（行会移动）。TODO 不算。条数是 `yc_review` 的第五个数（`problems`，`yc_review_put` 只在大于 0 时写出，四个数的旧记录照样能读），前 20 条的列表跟在数字那一行后面（`yc_review_list`：`路径 \t 行 \t 规则 \t 级别 \t 细节 \t 那一行代码`，core 不发英文，由 UI 组成文字），存在线程行的 review 列里，随 `EV_SUMMARY` 发出。界面：Git 视图的待验收栏多一段警告色的“N 个新问题”（悬停是列表）和按钮“让 agent 修”（`ui_review_fix`：标题加每条“- 路径:行: 文字  `代码`”追加到这个会话的输入框，不发送）；会话列表的“待验收”标记在有新问题时换成警告色。自测 LINTTURN（mock 的 “broken code” 写一个括号没闭合的 C 文件）。本机工具的检查（第 2 步）没有放进一轮结束后的比较里：工具的问题没有“之前”可比。

## 配置文件、重复定义和提示（lint 第 4 步，2026-12-01）

`syntax/lint_config.c`、`syntax/lint_code.c`（`yb_lint_ex` 的 `flags`；`yb_lint` 等于不带提示）：

- **配置文件**（警告）：JSON 同一对象里的同名键（文件能解析时才查，报在后一个上）；TOML 同一张表里的同名键、`[表]` 定义两次（`[[数组表]]` 可以重复；多行字符串和跨行的数组跳过）；YAML 同一层的同名键（块标量、跨行的引号字符串、流式集合跳过；`---` 开始新文档；`<<` 合并键不算；含 `{{` 或 `{%` 的模板文件不查键，Helm 的分支会故意重复）。**YAML 缩进里的 tab**是错误，只在这一行明显是键或列表项时报（标量的续行里 tab 可以是行内空白）。INI 不查：git config、systemd、php.ini 都靠重复的键和节。
- **同一作用域里定义两次**（警告）：`yb_symbols` 里名字、种类、容器、层级都相同的函数、方法、类型（不含变量：重新赋值是常态）。只对 C、Go、Rust、Python、JS、TS；两者之间任何可能让它们成为“二选一”的东西都让这条放弃：中间有比第一个缩进更少的行（`else`、另一个块的 `}`）、C 的预处理行、装饰器（Python 的 property setter）、`#[cfg]`、以 `;` 结尾的声明（原型、TS 的重载签名）、`get`/`set`；Go 的 `init`；C 只看顶格的（函数里的 `cui_row(...) {` 这类宏块会被符号表当成函数）。
- **提示**（设置“编辑器 > 问题 > 提示”，`editor.problemHints`，默认关；UI 把开关随分析任务带给工作线程，core 经 `RK_PROBLEMS` 的 extra 拿到）：`return`/`break`/`continue`/`throw`/`raise` 开头、在本行结束的语句之后，下一行代码缩进完全相同又不是块尾、`case`、`else`、标签、JS 的函数声明（提升）→“不会执行”；函数里 `let`/`const`/`var`/`local`/`:=`/Python 的 `name =` 声明的名字在整个函数里（注释除外，字符串算：f-string 和模板会用到）只出现一次 →“没用到”，`_` 开头、解构、多名字、用了 `locals()`/`vars()`/`global` 的不报。参数不查。提示画成灰色虚线，行号栏不加点，不算进状态栏的计数，F8 不跳。
- `symbols.c`、`scopes.c` 从 UI 的列表挪进了 core 的列表（`YC_SYNTAX_CORE`），core 的 `RK_PROBLEMS` 和一轮结束后的检查也跑这些规则；一轮结束后的检查不带提示。
- 门槛（`test_lint`）：错误级仍然零误报（加了 YAML 的 tab），**ycode 自己代码上的第 4 步警告也必须为零**；`YCODE_LINT_HINTS=1` 时把已知代码上的提示打印出来看（不判）。`fuzz_lint` 的首字节多了 TOML、YAML、JS、TS 和“带提示”位。

## 相对引用、Markdown 链接、块内重命名和词补全（lint 第 5 步，2026-12-01）

- `syntax/lint_refs.c`（纯）：`yb_lint_refs` 找出文件按相对路径指向的东西：C 系的 `#include "./x"`、`"../x"`（普通的 `"x.h"` 靠 `-I` 找，不知道，不查）；JS/TS 的 `from`、`import(`、`require(` 后面以 `./`、`../` 开头的字符串；Python 的 `from .mod import`（`from . import x` 不查：x 可能是名字）；Markdown 的 `[文字](路径)`、`![图](路径)`、`[id]: 路径`（代码块和代码段里的不算，带协议的、绝对路径不算）。同一文件里的 `#锚点` 在 `yb_lint` 里直接判：没有对应的标题（ATX、setext）或 `id=`/`name=` →“没有对应的标题”（警告）。锚点宽松比较：只留 ASCII 字母数字（小写）和非 ASCII 字节，去掉常见的中文标点，`%xx` 先解码，`-1`、`-2` 结尾的当作重复标题。
- `core/fs/refs.c`（`yc_check_refs`，只在工作线程上）：在磁盘上找（候选位置来自 `syntax/suggest.c` 的 `yb_ref_candidates`，和编辑器打开链接用的是同一份）：include 原样；import 试扩展名（`.ts .tsx .d.ts .js .jsx .mjs .cjs .mts .cts .json .vue .svelte`）、`/index.*`、TypeScript ESM 的 `./x.js` → `x.ts`，去掉 `?raw` 这类后缀；Python 按点往上走，试 `.py`、`.pyi`、`/__init__.py`、目录（命名空间包）；Markdown 链接去掉 `#` 和 `?`、`%xx` 解码后看文件在不在，在而且是 `.md` 又带锚点时读它（每个文件最多读 20 个）看有没有那个标题。找不到 →“X 不存在”（警告）。`RK_PROBLEMS` 和一轮结束后的检查都跑它；一轮结束后的检查对旧文本也跑一遍，只报这一轮新弄坏的。
- **块内重命名**（F2，`UI_K_RENAME`，`editor/complete.c`）：光标下的名字在包住它的最内层代码块里的每一处用法（`yb_usage_occurrences` + `yb_usages`）都选中成多光标，接着打字就一起改。顶层的名字不做（别的文件可能用它）。
- **词补全**（设置“编辑器 > 显示 > 补全单词”，`editor.wordComplete`，默认关）：光标在行尾、前面是 2 个字符以上的词时，本文件里以它开头、更长的词里出现次数最多的那个，剩下的部分以暗色画在光标后；Tab 接受，Esc 收起（光标动了再出现）。词表随分析一起算（`ED_WANT_WORDS`，大文件在分析线程上），每个文档最多 2 万个不同的词。只在行尾显示，不盖住后面的字。
- 测试：`test_lint` 的 step5（找引用、锚点、CRLF、在临时目录里的磁盘查找），**ycode 自己 `docs/` 里的相对链接和锚点必须全部找得到**（353 条）；`fuzz_lint` 加了 Markdown 和 `yb_lint_refs`、`yb_md_has_anchor`（跑出过一次空的末行越界，已修）；自测 RENAME（截图 `rename`）。

## 补全列表（2026-12-03）

打字时在光标下面弹出候选列表。设置“编辑器 > 显示 > 输入时显示补全列表”（`editor.suggest`，`PREF_SUGGEST`，**默认开**）。不接 LSP：候选只来自本文件、语言表和 core 给的目录。

- **光标处是什么**（`syntax/suggest.c`，纯函数，任何线程）：`yb_suggest_context` 只看光标所在的这一行（光标在 4096 字节以后就什么都不给）。行内扫一遍引号和注释（上一行开始、没在本行结束的字符串和注释看不到）。分几种情况：
  - Markdown：`](` 后面和 `[id]: ` 后面是路径（`LINK`），路径里有 `#` 时，`#` 后面是锚点；带 `://`、`mailto:` 的不给；在 `` ` `` 代码段里只给单词。
  - C、C++、ObjC：`#include "` 后面是路径（`INCLUDE`），以 `./`、`../` 开头的从文件所在文件夹找，否则是“裸的”；`#include <` 什么都不给。
  - JS、TS：`from`、`import(`、`require(` 后面，以及只有 `import '` 的那种，引号里以 `./`、`../` 开头时是路径（`MODULE`），包名什么都不给。
  - Python：`from .pkg.mod` 是路径（`PYMOD`），点换成路径：`from ..a.b` 就是 `../a/` 里的 `b`。
  - 任何代码里以 `./`、`../` 开头的字符串是路径（`PLAIN`）。在字符串和注释里只给单词。其余情况取光标前的词，以数字开头的不给。
- **单词**（`editor/suggest.c` 的 `words_list`）：本文件的符号（`kit_editor_symbols`，不含标题）、语言表的 `keywords` 和 `builtins`，再加词表（`complete.c` 的 `ed_words`，和词补全共用，两个设置有一个开着分析就会算）。词表按字节排序，用二分法只取首字母大小写两种开头的词，所以每次按键打分的词大约是全部的 1/26。打分用 `text/fuzzy.c`，**首字母必须对上**，前缀匹配加 1000，大小写也一致再加 100；名字加 40，关键字加 20，内置名加 15，单词按出现次数最多加 30。重复的只留一个，和已经打出的词相同的不列。没有手动打开（Ctrl+Space，`UI_K_SUGGEST`）时，打出 2 个字符才弹出（`SUG_WORD_MIN`）。
- **路径**：文件夹向 core 要 `RK_DIR`（UI 不读项目里的文件，R1），根是：从 root 开始的链接（`/` 开头）用 root；裸 include 用学到的 include 根；其他用文件所在的文件夹。`..` 走出 root 时不给。列表规则：`.git` 不列；点开头的只在打了 `.` 后列；git 忽略的只在打出了它名字的开头后列；当前文件自己不列；Python 只列包和 `.py`/`.pyi`；没打字时按目录的顺序（文件夹在前）。选中文件夹插入 `名字/`，列表接着列下一级（Python 只插入名字，不带点）。插入规则：
  - JS、TS：去掉 `.ts .tsx .js .jsx .d.ts`；文件里的相对 import 写 `.js` 的比不写扩展名的多（ESM 的习惯，`yb_suggest_habits_of` 看前 400 行）时，插入 `x.js`。
  - Python：去掉扩展名。
  - Markdown：空格和括号写成 `%20`、`%28`、`%29`。
- **按文件名搜全项目**：裸 include 和裸链接里还没打 `/`、已经打了 2 个字符时，再用 `RK_FILEINDEX` 按文件名打分（include 只要头文件）。索引很大时每帧只打 1 ms（`SUG_SCAN_S`），先显示已有的最好结果，底部写“正在查找”。include 插入从 include 根开始的路径，其他插入相对于当前文件夹的路径（必要时带 `../`）。**include 根**：在索引里找文件自己已有的裸 include（例如 `"ui/x.h"` 在 `src/ui/x.h`，根就是 `src/`），取出现最多的那个，每个文档、每个索引版本算一次。找不到就用文件所在的文件夹，C 编译器对引号 include 也是先找这里。
- **锚点**：`](#` 后面列本文件的标题（符号里的 `HEADING`），按 GitHub 的规则转成锚点（`yb_md_slug`：小写，空格换成 `-`，去掉标点和全角标点，保留其他非 ASCII 字符）。标题文字和锚点任一个能匹配就列。别的文件的锚点（`other.md#`）还没做。
- **按键和开合**：上下键、Page Up/Down 移动选中项，Tab 或回车接受，Esc 收起；Esc 收起后，在同一个词里继续打字不会再弹出，开始一个新词才会。列表跟着打字走：光标在没有编辑的情况下移动（点击、方向键）、执行编辑器命令（撤销、粘贴、保存等）、有多个光标、有选区、输入法在组字时，都会收起。列表开着时不画行尾的暗色词补全；两个设置都开着时，以列表为准。点击某一行会接受它，并把键盘焦点还给编辑器。
- **上限**：最多保留 60 项（`SUG_MAX`），多出来的显示“还有 N 项”；可见 9 行，多了可以滚动；弹层宽 380，放不下时 CUI 会翻到光标上面（`cui_layout.c`）。只在选中项变化（签名变了）时重新排序：签名包括上下文、词表的指针、符号的版本、目录和索引的版本，不是每帧都排。
- 词表的计数表跟着文本大小缩放（`complete.c`：至少 1024 格，最多 32768 格），小文件不再每次分析都 calloc 512 KB。
- 测试（补全列表）：单元测试 `test_suggest`（每种上下文、习惯、锚点）；`fuzz_suggest`（种子在 `tests/fuzz/corpus/suggest/`）；自测 SUGGEST（`tests/run.sh` 登记，900×700 窗口）：函数名、Tab 接受；Python 相对导入、回车接受；Markdown 链接列出文件夹，选中 `pkg/` 后接着列出 `mod.py`；锚点；Esc；include 按文件名找到并按学到的根插入；ESM 的 `lib.ts` 插入成 `lib.js`。截图 `suggest-words`、`suggest-path`。

## 打开链接和路径（2026-12-03）

- **从哪里打开**：编辑器里按住 ⌘（其他平台是 Ctrl）点击，悬停时链接加下划线、指针变成手形；或者光标放在链接上按 F12（`UI_K_DEFINITION`：光标处有链接或路径就打开它，否则照旧找定义）；Markdown 预览里直接点击（`cui_markdown` 返回的 `link`；原来预览里点链接什么也不发生）。对话里的 Markdown 也直接点击（2026-12-23，`views/mdtext.c`，见 `docs/ui.md` 的“对话里的 Markdown”）。
- **找出链接**（`syntax/suggest.c` 的 `yb_link_at`，纯函数，只看一行）：任何地方的 `http://`、`https://`（末尾的标点不算，自己配对的括号算）；Markdown 的 `[文字](目标)`、`![图](目标)`、`[id]: 目标`，点在文字上也算，`<带空格的路径>` 和 `"标题"` 会被处理；C 系的 `#include "..."`（`<...>` 不算）；JS/TS 的 import、require 里以 `./`、`../` 开头的路径（包名不算）；Python 的 `from .pkg.mod`；代码字符串里以 `./`、`../` 开头的路径。在注释里的只认网址。
- **找文件**（`editor/links.c`）：网址交给系统浏览器（`cui_app_open_url`）。路径用 `yb_link_split` 拆出 `#锚点`、去掉 `?查询`、解码 `%xx`，再用 `yb_ref_candidates` 列出可能的位置。这份候选和 core 的检查（`core/fs/refs.c`，“X 不存在”的警告）是同一份：import 试的扩展名、`/index.*`、TypeScript ESM 里 `./x.js` 对应的 `x.ts`、Python 的点和包，**两边不会不一致**（`refs.c` 已经改成调用它）。哪个候选存在由文件夹的文件索引（`RK_FILEINDEX`）决定，UI 不读项目里的文件（R1）。索引还没到时最多等 3 秒（`LINK_WAIT`，每帧重试）；不是 git 仓库（索引为空）时直接打开第一个候选。裸 include 先按文件所在的文件夹找，再找路径以它结尾的任何文件。Markdown 里以 `/` 开头的链接从 root 开始找。`src/a.c:12`（以及 `:12:5`，agent 回答里常见的写法）本身不是文件时，打开 `src/a.c` 并跳到第 12 行。索引里没有的候选（被 git 忽略的文件夹里的文件，比如 `research/`、`tmp/`）再看它所在文件夹的 `RK_DIR`（文件树用的列表，被忽略的也列出来），列表里有就打开，等列表的时间也算在那 3 秒里（2026-12-11；以前这类链接一律提示找不到）。都没有时弹出提示：“X 是一个文件夹”，或“文件夹里没有 X”。
- **回答里的写法**（2026-12-23，`bare`，从 root 找）：`file://` 和绝对路径在 root 里时换成相对路径再找（`from_folder`；不在 root 里的提示找不到）；`src/a.c:12-20` 跳到第 12 行；从 root 找不到时，找路径以它结尾的文件（`open_by_end`，`links.c` 或 `editor/links.c` 都行），一个就打开，几个就在点的地方出菜单选（最多列 `PICK_MAX` 40 个，再多的不列）。行内代码是不是文件由 `ui_link_is_file` 判断：先看样子（没有空格和通配、引号、括号，名字里有扩展名，最长 255 字节），再查文件索引，结果按（root、文字、索引版本）记在 1024 格的表里（撞上就换掉旧的），每帧最多花 1 ms（`SEEN_BUDGET`），没查完的下一帧接着查。
- **跳到锚点**：`#标题` 用 `yb_md_anchor_line`（`lint_refs.c`，和“没有对应的标题”这条检查用同一套宽松比较，`-1`、`-2` 后缀表示同名标题里的第几个）找到标题所在的行；GitHub 风格的 `#L12` 表示第 12 行。打开文件后，锚点最多等 5 秒（`ANCHOR_WAIT`），等到这个文件的编辑器或预览出现：编辑器把光标移到那一行，并把那一行滚到视口三分之一处；只开着预览时，预览滚到那一节并闪一下（和目录点击一样）。分栏时由编辑器跳，预览跟着同步滚动。
- 测试：单元测试 `test_suggest` 的 `links`（网址、Markdown、各种代码里的路径、拆分、拼接、候选、锚点行）；`test_lint` 仍然要求 ycode 自己 `docs/` 里 353 条链接全部找得到（验证 `refs.c` 换用共享候选后没有变化）；`fuzz_suggest` 加了 `yb_link_at`、`yb_link_split`、`yb_path_join`、`yb_ref_candidates`；自测 LINKS（`tests/run.sh` 登记）：⌘ 点击跳到另一个文件的标题行；Markdown 链接打开 TS 文件，里面的 `./lib.js` 打开 `lib.ts`；Python 的 `from .util`；裸 include `"w.h"` 找到 `c/ui/w.h`；不存在的文件给出提示；预览里的 `#tail` 滚到那一节，`b.md#second-part` 打开 `b.md`；被 git 忽略的文件夹里，预览中的 `c.md` 打开同一文件夹的 `c.md`（`ignored=1`）。截图 `link-heading`、`link-preview`。没有覆盖：编辑器里真实的鼠标 ⌘ 点击和悬停下划线（自测直接调用跟随函数）。对话里的链接由自测 CHATLINKS 真的用鼠标点（见 `docs/ui.md`）。

## 打字：配对、回车、注释、Tab（2026-12-03）

判断都在 `syntax/editing.c`（纯函数，只看光标所在的一行，单元测试 `test_editing`，`fuzz_suggest` 也跑它），编辑在 `editor/typing.c`，每个光标各做一次（`apply_all`）。

- **自动配对**（设置“编辑器 > 输入 > 自动补全括号和引号”，`editor.autoClosePairs`，默认开）：
  - 输入 `(` `[` `{` 时，如果后面是行尾、空白或 `)]};,:.>`，就补上右边那个，光标停在中间。
  - 引号只在语言有这种字符串时配对：`"` 要求 `double_quote_string`；`'` 要求 `single_quote_string`，而且语言没有 `apostrophes`；反引号要求 `backtick_string`，Markdown 也算。前一个字符是字母或同一个引号时不配对（`don't`、字符串的结尾）。在字符串里或注释里都不配对。
  - 输入的右括号或引号正好是下一个字符时，直接跳过它。
  - 在空的一对中间按退格，两个一起删（`ed_delete_pair`）。
  - 有选区时输入括号或引号，会用这一对把选区包起来，并且仍然选中里面的文字。
  - 一次输入多个字符（粘贴、输入法提交）不配对。
- **回车**（`yb_enter_plan`）：
  - 先保留这一行的缩进。
  - 行尾是 `{` `[` `(`、或者 Python 的 `:` 时，多缩进一级。
  - 光标在 `{|}` 中间时拆成三行，右括号回到原来的缩进。
  - 行注释（`//`、`#`、`///`）续上注释符；空的注释行再按回车，就去掉注释符、结束续行（设置“换行时续写注释”，`editor.continueComments`，默认开；`#!` 行不续）。
  - `/*`、`/**` 开头的行续上 ` * `；刚打出 `/**` 就回车时，下面再补一行 ` */`；` * ` 开头的行续上 `* `。这两种不受设置控制。
  - Markdown 的 `- ` `* ` `+ `、`1. `/`1) `（编号加一）、`- [x] `（续成 `- [ ] `）、`> ` 都会续上；空的项再按回车，就去掉标记、结束列表。
  - 只看这一行：上面几行开始的块注释或代码块看不到。
- **Tab**：插入文件自己的缩进单位，原来固定插 4 个空格。缩进单位先看文件已有的缩进（`yb_indent_detect`），没有就用语言表的 `indent_unit`。选区跨多行时，Tab 整体缩进这些行；Shift+Tab 整体反缩进，没有选区时反缩进当前行（原来 Shift+Tab 也是插空格）。
- **块注释**（⇧⌥A，`UI_K_BLOCK_COMMENT`，右键菜单里也有）：有选区时用语言的块注释包住选区，没有选区时包住这一行去掉首尾空白的文字；已经包着的就去掉，连同里面贴着的那个空格。语言没有块注释时什么也不做（Python）。原来的 ⌘/ 不变：有行注释的语言加或去掉行注释，CSS、HTML 这类包住整行。
- 测试：自测 EDITING（键按窗口送来的方式走编辑器的处理，`kit_editor_test_key` / `kit_editor_test_char`）：配对和跳过、退格删一对、`{|}` 回车、注释续行和结束、Shift+Tab、⇧⌥A、Markdown 列表续行和结束，截图 `editing`。

## 这一行是谁改的（2026-12-03）

照 Winc 的“当前行追溯”（`crates/winc-app/src/app/git/blame.rs`）：光标所在行的末尾，空 4 格，用小号暗色字写“作者, 时间 · 提交说明”（`editor/blame.c`）。设置“编辑器 > 显示 > 显示这一行是谁改的”，`git.inlineBlame`，默认开。

- **数据**：core 的 `RK_BLAME`（见 core.md）是磁盘上这个文件的 blame。Winc 用 `--contents -` 把编辑器里的内容交给 git；这里 UI 不往 core 送全文，改成在 UI 侧换算行号。
- **行号换算**：文档没有未保存的改动时，行号一一对应。有改动时，用当前文本和 `D.base`（上次读入或保存的文本）做行 diff（`yb_line_diff`），把当前行号换算成磁盘上的行号；改过的行不显示。文本停下 0.5 s 后才算（`BLAME_SETTLE`），每个版本算一次。超过 5 万行或超过 4096 个改动块时不算。
- **不显示的情况**：还没提交的行、有选区、有多个光标、行尾正显示词补全的暗色单词、正在用输入法组字、编辑器没有焦点。
- **悬停卡片**：已移除（指针移到行尾文字上不再弹出悬浮提交详情面板）。
- 测试：自测 BLAME（`tests/run.sh` 为它提交一次 `src/bl/a.c`，跑完撤掉这次提交，索引和其他文件不动）：显示提交说明；在上面插入一行、不保存，原来那一行（现在是第 2 行）仍然显示，新插入的行不显示。截图 `blame`。`fuzz_git` 加了 blame 解析器，种子在 `tests/fuzz/corpus/git/blame`。

## CSV 和 TSV 显示成表格（F14，2026-12-01）

- `.csv`、`.tsv` 和 Markdown 一样有“源码 / 分屏 / 预览”三种模式，预览是表格：`third_party/ybase/src/text/csv.c`（纯函数，`test_csv`、`fuzz_csv`）按 RFC 4180 的常见写法找出每一行的起点（引号里的分隔符、换行、`""`）、取一格（去掉引号）。第一行是表头，固定在上面；其余行用 `cui_virtual_list` 只构建看得见的（行高 26）；列宽按前 200 行量出来，限制在 48–320，最多显示 48 列、每格前 64 字节；表比视图宽时自己横向滚动。行在 UI 线程上建索引（最多 20 万行，超过的说明“只显示前 N 行”），所以只对 2 MB 以内的文件做表格，更大的提示看源码。自测 CSVTABLE（500 行、带引号里有逗号和换行的一格，截图 `csv`）。

## Markdown 里的网络图片（F10 的一半，2026-12-01）

- 设置“文件 > 网络图片”（`files.networkImages`，**默认关**）：关着时 `https://` 的图片显示它的文字和“设置里关闭了网络图片”，不发任何请求；打开后预览经资源 `RK_NETIMAGE`（core 在 NET 车道经 core/net 取（`docs/network.md`）：只认 https，跳转不会到 http、最多 3 次，10 MB、30 秒，失败显示“图片取不下来”）取回，再和本地图片一样解码、按需要的宽度缩小（`image_blob`，`RK_IMAGE` 共用）。`http://`、`data:` 和别的协议照旧显示文字。测试不上网：`tests/run.sh` 起 `tests/mock_net.py`，`YCODE_NET_TEST_MAP` 把 `https://example.test` 指到它（只在自测里认）。自测 NETIMAGE（截图 `net-image`）。
- **行内的图片还没做**：要 CUI 的行内排版支持固定尺寸的内联块，单独一项改 CUI，留着。

## 文字中间的图片（F10 的另一半，2026-12-02）

段落、标题、列表、表格里夹在文字中间的图片（徽章、句子里的小图标）：`mdpreview.c` 的 `md_inline_picture` 交给 CUI 的 `cui_markdown_opts.inline_image`。路径照单独成段的图片解析（`yb_path_resolve`；网络图片同样受设置的开关管），资源同样是 `RK_IMAGE` / `RK_NETIMAGE`，要 512 像素那一档；解码好之前、失败、开关关着时都显示原来的替代文字（不出骨架：一行里的空位比文字更乱），好了下一帧换成图。CUI 把它缩到行高以内（按比例）、不超过行宽，当作一个词换行。SVG 徽章不是 PNG/JPEG，照旧是文字。自测 MDIMAGE 加了一句带图的话（`inline=1`，截图 `md-pictures`）。

预览按标题把文件切成几节，一节一个 `cui_markdown`（2026-12-23 的几处修正）：切的时候记住围栏的字符和长度（`fence_c` / `fence_n`），四个反引号的围栏里可以有三个的，里面的 `#` 不算标题；引用链接和脚注的定义（`[id]: 地址`、`[^id]: 文字`）常在文件末尾，所以切的时候把定义行收到 `MD.defs`（上限 64 KB，超出的不收，对应的链接显示原文），作为 `.definitions` 交给每一节；任务框只读（`.tasks_read_only`，点了也不会改文件，所以不再像能点的样子）；行内代码是文件路径时可以点，从 root 找。

Markdown 预览里的 HTML（2026-12-11）：预览给 `cui_markdown` 打开 `.html`（CUI 那边的做法见 `docs/cui.md`），README 里常见的写法按 GitHub 的样子显示：`<div align="center">` / `<p align="center">` 里的文字和图片居中；`<img src width alt>` 单独成段时走上面的图片（`width` 是最大宽度，`96` 是点数，`50%` 是正文宽度的一半，不放大），夹在文字里时走 `inline_image`；`<table>` 的格子并排、格子里照样是 Markdown（标题、列表），`width="50%"` 定列宽、`valign="top"` 顶对齐，正文太窄（一列不到 160 点）时改成一格一行，`<th>` 居中加粗；`<ul>`/`<ol>` 有圆点和编号（`start=`）；`<details>` 默认收起（有 `open` 时展开），点 `<summary>` 那一行开合，有动画，没有 `<summary>` 时那一行是“详细信息”；`<b> <i> <s> <code> <kbd> <a href> <br>` 照字面意思；注释和其余 HTML 标签不显示；`Vec<T>` 这种不是 HTML 标签的照旧是文字。对话里不开（agent 回答里的 `<div>` 照原样显示）。分节（`split`）：`html_depth` 数 table、div、details 这些容器的开闭标签（只看以 `<` 开头的行、跳过反引号里的），在容器里的标题不分节，否则 `<div>` 里的 `# 标题`、格子里的 `### 标题` 会把元素切成两半（不在目录里列出）。自测 MDHTML（`tests/unit/data/markdown/html.md`：`sections=3 headings=2`，截图 `md-html`、`md-html-table`），CUI 的 `test_markdown_html`，`fuzz_markdown`。不做：`style=` 和 `<font color>`，GitHub 也把它们去掉。

## 在预览里直接编辑 Markdown（第 24 批，2026-12-23）

设计：`docs/design/editor/markdown-live.md`（ML）和 `markdown-insert.md`（MI）。文档是编辑器的（YKit 的 `kit_editor_doc_*`：撤销、剪贴板、保存、备份、磁盘冲突都是它的），排版和“原文偏移 ↔ 屏幕位置”是 CUI 的（`cui_markdown_opts.edit`，见 `docs/cui.md`），写作规则是 ybase 的（`text/mdedit.h`、`mdcells.h`、`mdhtml.h`，纯函数，各返回一处改动）。`src/ui/editor/` 里的分工：

| 文件 | 内容 |
|---|---|
| `mdpreview.c` | 分节、排版、滚动；超过 8 KB 的节在段落之间再切开（`CUT_BYTES`） |
| `mdlive.c` | 光标、点击、拖选、方向键、输入法、滚动跟随 |
| `mdwrite.c` | 回车、退格、Tab 和 `UI_MD_*` 命令（快捷键、命令面板、右键菜单、“/”共用） |
| `mdinsert.c` | “/”列表、选区上的工具条 |
| `mdpaste.c` | 粘贴：网址、表格、网页、图片 |
| `mdtools.c` | 表格旁的“+”条和行、列把手，代码块的语言按钮和列表（`markdown-insert.md` MI5、MI6） |

- **只有单独预览能编辑**，分栏不能。点进去才打开文档，在这之前和只读预览一样；`PREF_MD_LIVE` 关掉就是只读。超过 1 MB（`LIVE_MAX`）时只能看。
- **按键在两帧之间到，用上一帧的排版回答**。答不了（位置不在视口里，或文字刚变过）就进队列，下一帧再做，后面的键跟着排队，顺序不乱；等 4 帧还不行就只按文本处理。翻页也这样：滚动后的排版出来之前，后面的键等着。
- **标记的显示**：按 `reveal` 位置显示一个元素的标记。按住鼠标时不变，松开 0.3 s（`SETTLE`）后才更新，所以双击、三击落在原处。
- **光标不丢**：打字、移动后滚到离边缘一行以内；上方内容变高（图片到了、别的程序改了文件）时，光标那一节用 `cui_scroll_anchor` 锚住。
- **文末**：最后的换行不显示，⌘↓、⌃End、向下到头都停在它前面。最后一块不是段落时再按 ↓，在后面开一个段落。正文下方的空白也算正文，点了到文末。
- **一次操作一步撤销**：“/”命令和粘贴块要先去掉一段再插入。`md_write_over` 在克隆的文本上去掉那段、算出改动，再折回原文的位置，合成一处替换。
- **粘贴的图片**经 `CMD_PICTURE` 由 core 写（`files.c` 的 `yc_picture_put`），回 `EV_FILE_OP` 后插入链接。同时最多 8 张在路上，60 秒没有回音就提示失败（旧版本的 core 不认识这条命令）。
- 测试：自测 MDLIVE（`mdlivetest.c`，每个用例是一段文字、一串点击和按键、预期的文字和光标；剪贴板是测试自己的，不碰系统的），同一套再对 `docs/*.md` 走一遍，检查只多了打的那个字、撤销后逐字节一样；ybase 的 `test_mdedit`、`test_mdcells`、`test_mdhtml` 和对应的 fuzz。

## 图片预览由 core 解码（U19 的一半，2026-12-01）

- 文件标签和文件面板里的图片预览不再在 UI 线程上 `cui_image_load`，改用图片缓存的 `ui_picture_use`（`RK_IMAGE`，core 在 IO 车道解码、长边最多 2048），等待时出骨架，读不了时显示原因；`check-deps.sh` 里 `views/files.c` 的 R1 例外去掉了。自测 IMGPREVIEW（截图 `image-preview`）。
- 剪贴板图片的读取还在 UI 线程（AppKit 的读取必须在主线程）；转成 PNG 和缩略图的解码已挪到粘贴自己的线程（U19，`look/thumbs.c` 的 `PT`）。
