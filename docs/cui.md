# 加进 CUI 的改动

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。 每项改动另记在 third_party/cui/README.ycode.md 和 CUI 的 CHANGELOG。

## 已加入 CUI

- 修复（2026-12-09）：帧中间给的滚轮（自测在构建时注入的；真的滚轮在帧开始前就到了，选目标时已知方向）选目标时还不知道方向，以前落到指针下最内层的滚动区，哪怕它的内容放得下、动不了；代码块变成横向滚动区以后，对话里一个短代码块就把自测的滚轮吃掉了（自测 SCROLLFOLLOW 失败）。现在不知道方向时取最内层能动的那个（`cui_core.c` 的 `cui__compute_hot`）。知道方向时的选法不变。
- 修复（2026-12-09）：输入法的预编辑和正文一起排版（`cui_textedit.c` 的 `cui__edit_shown`：组字时把预编辑插到光标处的临时文本）。多行输入区里它会折到下一行、输入区随之长高（输入框 `cui_chat_composer` 量行数也用它），单行输入框滚到能看见，告诉输入法的位置是预编辑里的光标。以前预编辑在绘制时硬插进光标那一行，不参与折行，写到行尾就超出右边被裁掉，中文输入法的预编辑看不到。CUI 测试 `test_ime_composition_end`，ycode 自测 COMPOSER_IME。
- Dock（第 14 批 D3，2026-12-09）：`cui_dock_opts.steady`（指针到图标的距离按图标未放大时的位置量，放大不会把图标挪离指针，大小一次稳定）、`.max_width`（不超过给定宽度，图标照原来的规则缩小）、`.scroll`（缩到最小 24 还放不下时横向滚动，这时不放大）；`cui_dock_item_opts.paint` / `.paint_data` / `.paint_size`（项目由应用自己画，按它放大后的矩形）。全为零时和原来一样：组件截图 `dock`、`dock-dark` 和改之前逐字节一致。CUI 测试 `test_dock_steady`。项目 Dock 经 `kit_dock` 用它。
- 字形图集在一帧中间变大（`cui__atlas_grow`）时，这一帧里已经发出的文字四边形的纹理坐标还是按旧尺寸算的，整帧文字采样错位，看起来是整个窗口闪一下（打开文件、切 Markdown 预览这类一次来很多新字形或字号的时候；图集每 300 帧会收缩，所以反复出现）。现在变大时把已发出的文字顶点的 uv 按比例缩放（`cui_draw.c` 的 `cui__draw_scale_atlas_uv`），`cui__draw_run` 每个字形取完再读图集尺寸；CUI 测试 `test_atlas_grow_midframe`。图集到 4096 上限、整个重置的那一帧仍会缺字（很少见）。
- 修复（2026-12-04）：文本以换行结尾时（输入框末尾 Shift+Enter），`cui__edit_lines` 在换行已经产生的空行之外又加了一行，输入区高一行、光标落在下面一行，打一个字才恢复；现在只在折行没有产生那一行时才加（CUI 测试 `test_composer_trailing_newline`）。
- `cui_popover_opts.hover` / `.border`：悬浮卡（2026-12-03）。锚点（`cui_popover_anchor`）或卡片上有指针就一直开着，离开两者约 0.25 s 后关；按下别处不关，所以卡片里的文字能选、按钮能按。编辑器的问题卡片用它（`editor.c` 的 `problem_card`）。kit 里对应 `kit_popover_opts.hover` / `.border`。
- `cui_animate_ease`：按固定时长走标准缓动（cubic-bezier 0.4, 0, 0.2, 1）；弹簧在前两帧就走完大半，大块布局变化（最大化）看起来像卡一下再跳过去。kit 里是 `kit_ease_progress`（220 ms）。
- `cui_scroll_get`：读取滚动位置，用于虚拟化；`.user_dy` 是这一帧滚轮或滚动条造成的移动（区分用户滚动和程序滚动）。
- 滚动锚点 `cui_scroll_anchor`：滚动区里指定一个节点，它上方的内容变高变矮时，同一次布局里修正偏移，屏幕上不动；`cui_scroll_stick_end`：偏移贴在这次布局的内容末尾；`cui_scroll_jump`：不带动画的 `cui_scroll_to`。对话的虚拟化靠它们。
- `cui_input_preedit`：输入法组字串内联显示，已接 macOS、Win32、SDL2 和 X11。X11 先要 on-the-spot（`XIMPreeditCallbacks`），输入法不支持就退回 over-the-spot。
- `cui_selectable`：跨段落和 markdown 的文本选择与复制。
- 编辑器行号栏标记 `.line_marks`：用于 git 改动和评审批注。
- `cui_font_load_memory_face`：按序号加载字体集（`.ttc`）里的某个 face。
- `cui_missing_glyphs`：报告所有已加载字体都没有的字符，每个字符只报一次，由应用去找系统字体。
- 外部高亮 `cui_syntax_span`：代码块、编辑器用 `.spans`，diff 用 `.old_spans`/`.new_spans`，markdown 的代码块用 `.code_spans` 回调。
- 另外 13 种语言的内置高亮。
- 自绘标题栏 `cui_app_desc.custom_titlebar`（macOS：全尺寸内容视图、红绿灯位置、`cui_app_drag_window`；Windows：`WM_NCCALCSIZE` 去掉系统标题栏、保留 DWM 阴影与 Win11 圆角和边缘缩放、`WM_NCHITTEST` 处理顶部 5 px 缩放边、`cui_app_drag_window` 发 `WM_NCLBUTTONDOWN(HTCAPTION)` 走原生拖动和 Aero Snap；Linux X11：`_MOTIF_WM_HINTS` 去系统装饰、四边/四角 5 px 悬停缩放光标并通过 `_NET_WM_MOVERESIZE` 走窗口管理器原生缩放与拖动；两者双击切换最大化/还原，由应用在右上角共用一套 34 px 一体化顶栏与最小化/最大化/关闭按钮）。macOS 视图不让 AppKit 拖窗口（`mouseDownCanMoveWindow` 为 NO，否则按在按钮上稍一移动就拖走窗口、放大的窗口还原），双击也交给应用；所以标题栏那一条里每个栏的空白处都要用 `ui_drag_area`（`chrome.c`）标出来，新加的顶栏照此做。
- 主题构建钩子 `cui_set_theme_builder`：应用的配色随深浅色切换一起动画。
- `cui_theme.syntax[]`：应用自己的语法颜色。
- `cui_font_set_plain_advances`：某个字体只按字形 advance 排版，不做字距调整，也不加 CUI 为自带字体调的按字号 tracking。SF Pro/SF Mono 开着它，文字宽度才和 Winc 一致（Winc 只对 emoji 整形）。
- `cui_app_desc.hidden` 在 macOS 上同时不进 Dock、不抢焦点（静默自测用）。
- `CUI_KEY_LEFT_BRACKET` / `CUI_KEY_RIGHT_BRACKET`：各后端都报告 `[` `]`，用于 ⌥⌘[ / ⌥⌘] 折叠。
- `cui_draw_text_slanted`：绕基线倾斜的文字（模拟斜体），预览标签的标题用它（Winc 的 0.25）。
- 调试构建里同一帧两个可交互部件 id 相同时，CUI 在 stderr 报一次（`cui: two interactive parts share id ...`，带两个矩形）：它们共用悬停和点击，一次点击会被两个都收到（侧栏的收起、展开按钮曾经同名，点收起又被展开）。同一帧里可能同时出现的按钮要用不同的 id 或 `cui_push_id`。
- 一帧之内，按键之后才到的修饰键变化留到下一帧生效（`late_mods`）：快速按 ⌘, 时 ⌘ 的抬起常和按键落在同一批事件里，原来这一帧看到的修饰键是 0，快捷键丢失（帧越慢越常见）。
- `cui_hovered_id`：这一帧鼠标下的可交互部件（按上一帧布局、裁剪和浮层命中），构建之前就知道；`ui_hovering` 用它，所以被滚动区裁掉或被标题、菜单盖住的行不再算悬停。
- `cui_theme.menu`（`cui_menu_look`）：菜单的行高、留白、宽度、分隔线、圆角、高亮色，以及 `instant`（开合和高亮不做动画）。ycode 用 Winc 的尺寸：行 24、上下 5、分隔线 9、无动画；高亮和列表行的悬停一样（2026-11-27 起不再是强调色底）。所有条目的颜色由 kit 的 `kit_item_color` 统一：悬停（以及菜单里指针和键盘共用的当前项）用 hover，选中或当前的一项用 selected（列表没有键盘时用 selected_unfocused），按下或打开着的按钮才用 selected_inactive；行画底色用 `kit_row_band`（卡片里，左右缩 8）或 `kit_item_band`（弹层里），不要自己挑颜色。菜单往下移时上一项多亮一帧的问题已修（`cui__menu_nav_lit`）。
- `cui_composer_opts.focus`：这一帧把键盘交给对话输入框（待验收栏的“继续”）。
- 换行在中日韩文字之间也可以断（修复：原来只在空格处断，中文段落只在偶尔的空格处换行，留下很短的一行）；句末标点（，。、！？）…）不放到行首。可换行文字的最小宽度（`cui__text_min_width`）按同样的断点算（12-02 修复：原来只按空格分词，空格少的中文说明要一整句的宽度，把设置的卡片撑出右边距）。
- 菜单放不下时滚动（修复：原来超出 `max_height` 或锚点一侧空间的菜单项被裁掉、滚不到）：`cui__popup_begin` 对菜单在面板里开一个填满它的滚动区；放得下时排版不变（组件截图逐字节一致）。别的弹层不加，它们自己排版：里面的长列表用 `.height = CUI_FILL` 的滚动区占剩下的空间（分支卡片那样，搜索框留在外面）。
- `cui_paint_overlay`：页面画完后、浮层之下再画一层，不参与命中；截断的行悬停时展开全文（`ui_reveal`）用它。
- `cui_input_opts.bare`：没有自己外框的输入框，嵌在应用自绘的框里（搜索框、查找框、命令面板、名字输入）。
- `cui_box.scale`：绕中心缩放绘制（命中跟着缩放，布局不变），命令面板放大进场用它。
- `cui_popover_anchor`：弹层按一个矩形定位，用于画在画布里的部件（状态栏的分支项）。
- 在鼠标处弹出的右键菜单按内容定宽，不再至少和被点的那一行一样宽。
- `cui_menu_look.check_left`：勾选标记放在菜单项左侧的一列（桌面菜单的做法）；用指针打开的菜单一开始没有高亮项（修复：原来第一项看起来像已选中）。
- 弹层裁掉放不下的内容，按锚点上下两侧的空间定高（修复：内容画到卡片外面）；右键菜单在被右键的部件上按下时关闭（修复：编辑器的菜单点编辑器不关）；`cui_popover_opts.menu` 让应用自己的按钮打开菜单样式的弹层；勾选列只在有勾选项的菜单里出现。
- 窗口失去焦点时菜单和弹层关闭（和在外面按下一样）；`cui_popover_keep_open` 让某个弹层保持打开。
- `cui_composer_opts.button_size`、`.round_buttons`：输入框的附件和发送按钮的大小，以及画成圆形。
- `cui_popover_opts.motion`：菜单样式的弹层在菜单外观是无动画（`instant`）时仍然淡入、放大、滑入；输入框的选择菜单用它。
- `cui_canvas_opts.unclipped`：画布的绘制可以超出自己的矩形（仍受外层裁剪），对话里展开的工具组用它画一条穿过条目间距的竖线。
- 输入框：`CUI_COMPOSER_PREV` / `_NEXT`（光标在首行按 ↑、末行按 ↓，给应用做历史）、`.caret_end`（光标放到末尾）、`CUI_COMPOSER_FOCUSED`（文字有键盘，⌘S 暂存用）、`.attachment_images`（附件块的缩略图）。
- 菜单项自己画的图标 `cui_menu_item_opts.icon_paint`（16×16，不接输入，点击归菜单项）：kit 的 `kit_menu_item(.brand = agent id)` 用它在 agent 菜单里画每个 agent 的标志，没有标志的画终端图标；`cui_menu_keep_check_column`：只构建可见行的长菜单（模型菜单）在勾选项滚出视图时保留勾选列，名字不左移。
- 剪贴板里的图片和文件：`cui_app_clipboard_image`（PNG 字节；macOS 读 PNG/TIFF，Windows 读 “PNG” 格式或 CF_DIB 转 PNG（`cui__png_encode`，软件渲染器里那份 stb_image_write），X11 读 image/png；剪贴板上有文件时算没有图片，因为文件管理器会顺带放图标）、`cui_app_clipboard_files`（文件 URL、CF_HDROP、text/uri-list）；输入框在文本里按粘贴时报 `CUI_COMPOSER_PASTE`（文字照常粘进去）。SDL2、GLFW 报没有。分两半（U19，2026-12-01）：`cui_app_clipboard_image_raw` 只读出剪贴板原样的字节和格式（`CUI_CLIP_PNG` / `TIFF` / `DIB`，必须在 UI 线程，读的上限是 PNG 上限的 4 倍），`cui_clipboard_image_png` 在任何线程把它变成 PNG（macOS 用 `NSBitmapImageRep`，Windows 用原来的 DIB 转换）；原来的 `cui_app_clipboard_image` 由这两半组成，行为不变。
- diff 视图下的批注行：`cui_diff_opts.notes` / `.note_count`（`cui_diff_note`：哪一边、第几行、文字），每条是那一行下面一行同高的着色行（只显示文字的第一行），它所在的未改动段不折叠；`cui_diff_view_rows` 里是 `CUI_DIFF_ROW_NOTE`（`hidden` 是下标）。Git 视图的 diff 标签用它显示批注（F8）。
- markdown 里文字中间的图片：`cui_markdown_opts.inline_image`（`cui_md_picture`：纹理和点数大小，返回 false 照旧显示替代文字）。`cui_markdown.c` 的 `md_pictures` 在排版前把这个图片链接的替代文字换成一个 `MS_IMAGE` 段（不超过行高减 2、不超过行宽，按比例缩），排版时当一个不拆开的词，画在那一行里居中；不是链接（不能点、没下划线），选择文字时跳过。没有给钩子时完全照旧（F10，2026-12-02）。
- 选区在哪里：`cui_selectable_where`（上一次排版里选区第一行和最后一行的窗口坐标、是否还在拖），对话里浮在选区下面的“引用到输入框”用它定位（2026-12-03）。
- 应用自己画的文字加入选区：`cui_selectable_lines`（画布刚建完后给出它的各行，相对画布左上角，每帧给；文字被复制）、`cui_selectable_bands`（画布的 paint 里取这一帧选区在它上面的条带，画在文字下面）；在这样的画布上按下也开始选择（画布自己的按下和点击照常）。对话里的代码块（`codeblock.c`）用它。有底色的盒子（表格、气泡）里的文字：选区条带由最内层有底色的祖先在底色之上、文字之下画（`cui__paint_under`，包住它原来的 paint），以前被底色盖住。`cui_table_opts.passive`：行不接指针（悬停高亮按位置算），markdown 的表格用它，按在表格里能开始选择（2026-12-03）。
- 输入框（`cui_chat_composer`）：`atoms`（正文里整块编辑的字符串，转给 `cui_input_opts.atoms`：删除范围扩到整个、光标和选区端点不停在中间，`cui_textedit.c` 的 `cui__atoms_grow` / `cui__atoms_snap`）、`insert`（这一帧在光标处插入，两边补空格，从没编辑过时插到末尾）、`CUI_COMPOSER_CHANGED`（这一帧正文被改了）、`attachment_icons` / `attachment_tips`（每块的图标和悬停提示）、`opened` / `CUI_COMPOSER_OPEN`（点了哪一块）（2026-12-03）。`atom_color`（`cui_input_opts` 和 `cui_composer_opts`：整块编辑的字符串用这个颜色画、底下垫一层它的浅色，输入框里的 `@名字`）（2026-12-03）。
- 滚动：`cui_scroll_stick_end` 在用户往上滚（滚轮、拖滚动条，`user_dy < 0`）的那一帧让路；`cui_scroll_info.target_y`（偏移要去的位置）（2026-12-03）。
- `cui_text_opts.break_anywhere`（kit 的 `kit_text(.anywhere = true)`）：换行的文字里比一行还长的词在行尾断开，最小宽度不再是最长的词（CSS 的 `overflow-wrap: anywhere`），命令、路径、URL 用（2026-12-03）。
- `cui_scroll_hold(ui, key, on)`：在时内容高度只增不减（缩掉的留成末尾的空白），但只保留一会儿：短了超过 3 s（`CUI_HOLD_SECONDS`）即使还开着也收掉；关掉后约 0.1 s 收掉，换 key 立刻清掉；markdown 新视图第一次排版用外面最近一个排过版的盒子的内宽（2026-12-03）。
- `cui_strings.month_year` / `.prev_month` / `.next_month`（2026-12-09）：日历标题的格式（`%M` 月名、`%Y` 年，中文“%Y年%M”）和翻月按钮的提示。ycode 经 `kit_date_strings` 按界面语言设整张表（`common.ftl` 的 `cal-*`），用 CUI 日历的地方都先调它。
