# YKit 的 gallery

2026-12-21 定，12-22 做完（五步都做了） · 上级设计：[共享库](libs.md)（LB3 YKit、LB8 每个库都要带的） · 代码在 `yaibest/ykit` 的 `examples/`、`tests/`、`tools/`

YKit 有了 gallery，就能在它自己的仓库里看到、截图、fuzz 每一个部件，不必再跑整个 ycode。这份设计讲做成什么样、和 ycode 的测试怎么分工；分几步做在末尾的“步骤”一节。

## 已定的决定（KG0）

| 决定 | 说明 |
|---|---|
| 首先是测试工具，其次才是演示 | 同一套页面函数给三个程序用：交互式的 `ykit_gallery`、无头截图的 `ykit_shots`、随机输入的 `ykit_fuzz`。只有一个演示程序、截图和 fuzz 不用它，就等于没做 |
| 不依赖 ycode 和 YRemote | 只链 `ykit`（加上可选的 `ykit_term` / `ykit_editor`），`kit_host` 由 gallery 自己给，部件的数据都是假的 |
| 截图不提交基线 | 和 ycode 的 `tools/shot-diff.sh` 一样，拿改动前的提交做基线，逐字节比。仓库里不放 PNG |
| 只用软件渲染 | 截图和 fuzz 都用 CUI 的 `cui_sw_renderer`，结果和 GPU、窗口系统、显示器缩放无关 |
| i18n 是框架的一部分（2026-12-21 用户定） | 桌面界面框架必须带国际化。Fluent 子集的运行时和生成器从 ycode 挪进 YKit，YKit 自己部件的文字也由它带着多种语言；gallery 的文字照应用的方式接入，界面上能切换语言，截图也拍多种语言（见 KG8） |
| 语言归程序（2026-12-22 用户定） | 有哪些语言、用哪种由程序定，YKit 只带自己部件的语言包，缺的退回英文，程序可以补（见 KG8 的“语言归程序”） |
| CI 的基线现拍（2026-12-21 用户定） | 每次在 PR 的 merge-base 上拍一次再比，不存截图 |
| 语言 | 纯 C99、Apache-2.0，和 YKit 一样 |

## 为什么要做

- **YKit 自己没有测试。** 仓库里只有 `include/` 和 `src/`，没有 `tests/`、`examples/`，和 LB8 的要求（测试、fuzz、CI）对不上。
- **现在要验证 YKit 的改动，只能跑 ycode。** `tools/shot-diff.sh` 要起完整的 ycode 和 mock agent，三种尺寸约 2 分钟，拍出 33 张整窗口截图（`LAYOUTSHOTS`）。这些截图拍的是窗口的骨架，askcard、composer 的浮动列表、stepper、segmented、charts、窄窗口里的对话框都不在里面。
- **能检查库的边界。** 部件如果在 `kit_host` 没填的时候崩溃或画错，说明它还偷偷依赖 ycode。gallery 不填 host 的那一套截图就能把这种情况暴露出来。
- **能对照界面规则。** CLAUDE.md 的“可视区域与尺寸”和“动画”两组规则，现在只能在 ycode 里造几百条数据、开小窗口去看。gallery 可以把“900x700、500 行”做成固定的一页。
- **YRemote 和以后的程序有一份部件目录可查。** 能看到有哪些部件、有哪些状态、在 Night 和 Day 下各是什么样子。

## 现状（12-21 实测）

- 在 scratchpad 里单独 `add_subdirectory(cui)` 和 `add_subdirectory(ykit)`，只链 `ykit`、不调用 `kit_set_host`，用 `cui_sw_create` 无头跑了 `kit_look_install`、`kit_motion_enable(false)` 和三帧：编译、链接、运行都通过（rc=0）。`libykit.a` 里没有需要应用提供的符号（没有未定义的 `kit_*` / `ui_*` / `yc_*` / `yb_*`）。也就是说，YKit 现在就能脱离应用跑起来。
- 时间是确定的：动画都走 `kit_clock_*`，读的是 `cui_time(ui)`，而 `cui_time` 由每帧的 `cui_begin_frame(ui, dt)` 推进。无头时每帧固定 1/60 s，所以同样的帧数画出的结果相同。要拍动画中间的某一刻，用已有的 `kit_motion_freeze(at)`。
- YKit 的部件都不读文件，`src/*.c` 里没有 `fopen` / `opendir` / `getenv`。文件浏览器（`kit_file_browser_ex`）通过 `cui_file_list_fn` 回调取条目，gallery 给它一份假的列表就行。
- 文字现在分在三处：
  - CUI 自带的文字（日历的月份和星期、Markdown 的“Details”、diff 折起的行、文件浏览器的列名）用 `cui_set_strings` 替换，没替换就是英文。ycode 在 `src/ui/look/cuistrings.c`（45 行）里用自己的 `.ftl` 填这份表，2026-12-19 拆库时特意留在 ycode，因为当时 YKit 不带语言。
  - YKit 自己的几个词：设置行的“Reset”、时长、折叠区的计数，经 `kit_host` 向应用要，没给就是英文。另有写死的“Night”“Day”（`theme.c`）和“Starting”（`term.c`）。
  - 应用的文字：ycode 用自己的 Fluent 子集（`src/ui/lang/tr.c` 232 行，`tools/gen-i18n.py` 323 行，en-US 和 zh-CN）；YRemote 是一张手写的表（`src/ui/strings.c`，491 行）。两个应用各写了一套。
- 手机端已经在用 ycode 的 `.ftl`：`tools/gen-mobile-strings.py` 复用 `gen-i18n.py` 的解析器，生成 iOS 的 `strings.json`。它不用 C 的运行时。
- 现在的部件：`kit.h` 一个头文件 118 个函数，分为 rows、fields、buttons、cards and popovers、widgets、controls、charts 七组。另有 `split.h`、`stack.h`、`tree.h`、`tabs.h`、`dockbar.h`、`toolrow.h`、`msgcard.h`、`askcard.h`、`composer.h`、`term.h`、`editor.h`、`tray.h`。

## 结构（KG1）

```
ykit/
  include/ykit/i18n.h  Fluent 子集的运行时（见 KG8）
  src/i18n.c
  src/i18n/            YKit 自己的文案：locales/<语言>/kit.ftl，生成 kit_tr_table.c、kit_tr_ids.h
  tools/gen-i18n.py    生成器（从 ycode 挪过来，加上参数）
  examples/
    locales/<语言>/gallery.ftl   gallery 自己的文案（第三份目录，照应用的方式接入）
    gallery_ui.h       gallery 的状态结构、页面枚举、gallery_frame()
    gallery_ui.c       侧栏、页面的切换、Night / Day 和 host 的开关
    gallery_pages.c    基础控件的页（kit.h）
    gallery_work.c     布局和工作台部件的页（split、stack、tree、tabs、dockbar）
    gallery_agent.c    agent 部件的页（toolrow、msgcard、askcard、composer）
    gallery_term.c     终端的页（只在有 ykit_term 时编进来）
    gallery_editor.c   编辑器的页（只在有 ykit_editor 时编进来）
    gallery_data.c     假数据：行、文件列表、工具调用、消息、问题、图表序列
    gallery_host.c     gallery 的 kit_host（见 KG3）
    gallery.c          交互式程序：cui_app_run + gallery_frame
  tests/
    shots.c            每一页 × 每种组合 → PNG（见 KG4）
    fuzz_gallery.c     随机输入（见 KG5）
    CMakeLists.txt
  tools/
    shot-diff.sh       capture / compare，和 ycode 的同名脚本用法一样
```

- 每个文件按领域拆分，超过 2000 行就继续拆，规则和 ycode 一样。
- CMake：`YKIT_BUILD_EXAMPLES`、`YKIT_BUILD_TESTS` 两个选项，在 YKit 是顶层项目时默认打开，被 ycode、YRemote 作为 submodule 引入时默认关闭（照 CUI 的 `CUI_IS_TOP_LEVEL`）。ycode 的构建不会多出任何东西。
- 单独构建 YKit 时要有 CUI。`examples/` 和 `tests/` 的 CMake 在没有 `cui` target 时去找相邻的 CUI（`YKIT_CUI_DIR`，默认 `../cui`）；`ykit/CMakeLists.txt` 本身仍然要求由父项目先加 CUI，这一点不变。
- `ykit_editor` 依赖 ybase，单独构建时同理用 `YKIT_YBASE_DIR` 指过去。没指的话就不编编辑器页，不算失败。

## 页面（KG2）

每页都同时演示部件的各种状态：平常、hover、按下、禁用、聚焦、出错、空和满，能出现的才放。

| 页 | 内容 | 数据 |
|---|---|---|
| Language | 当前语言、语言列表（每种语言用它自己的名字显示）、复数（0、1、2、5、21、1000 各一行）、`$platform` 的分支、K / M / B 和时长、缺译回退到英文的例子、伪语言和 RTL 下的同一组部件 | 无 |
| Look | Night / Day 的配色色板（`kit_palette`）、强调色、line icons 全集、`kit_text_top` 的对齐线、`kit_fit_text` 的中间省略 | 无 |
| Rows | `kit_row_band` / `kit_item_band` / `kit_item_color`、group header、`kit_fold_*`、子行缩进 `KIT_CHILD_INDENT` | 30 行 |
| Fields | `kit_field_*`、`kit_input_ex`、`kit_textarea_ex`、`kit_search_field`、出错和禁用 | 无 |
| Buttons | `kit_button(_ex)`、`kit_tool`、`kit_icon_button(_on)`、`kit_chip_ex`、`kit_keycap`、`kit_link`、`kit_copy_button` | 无 |
| Controls | `kit_switch`、`kit_stepper`、`kit_segmented`（滑块切换）、`kit_select`、`kit_checkbox`、`kit_date_range` | 无 |
| Settings | `kit_section_*`、`kit_setting_begin_ex` 的各种行（带重置按钮）、`kit_section_note`、`kit_nav_item` | 20 行 |
| Menus | `kit_menu_*`、`kit_dropdown_begin_ex`、`kit_select_field_begin`、`kit_context_menu_begin`、带快捷键的项、勾选列 | 一份 200 项的菜单（测它自己滚动） |
| Overlays | `kit_dialog_*`（内容超长的和很短的各一个）、`kit_modal_*`、`kit_popover_*`、`kit_tooltip`、`kit_hover_card_*`、`kit_toast` | 长文本 |
| Feedback | `kit_loader_ex` 的各种样式、`kit_spinner`、`kit_skeleton(_box)`、`kit_shimmer`、`kit_glow_*`、`kit_alert`、`kit_badge`、`kit_empty` | 无 |
| Data | `kit_list_card_*`、`kit_list_item`、`kit_json_view`、`kit_image_view` / `kit_picture`、`kit_file_browser_ex`、`kit_tile_*`、`kit_dock_*`、头像 | 假文件列表 500 项、内置的一张小图 |
| Charts | `kit_stat_tile`、`kit_bar_chart`、`kit_heatmap`、`kit_meter`、`kit_series_color`、`kit_count_text` / `kit_duration_text` 的各种量级 | 固定序列 |
| Layout | `kit_split_*` 的开合、最大化、窄时浮起，`kit_stack_section_*` 的折叠、拖动 | 无 |
| Workbench | `kit_tree_row_paint` 和 guides、`kit_tab_paint`（含 lift、close）、`kit_dock_handle_paint` 和 slots | 一棵 300 个节点的树、20 个标签 |
| Agent | `kit_tool_row_paint` 的每种工具和状态、`kit_msg_card_build`、`kit_ask_card`（权限、多个问题、`kit_choice_row`、`kit_key_button`）、`kit_composer`、`kit_float_list_begin`（@ 提及和 / 命令）、`kit_chip_menu_begin` | 假的工具调用、消息、问题，100 条命令 |
| Stress | 小视口（900x700 和 600x400）下的长列表、长路径、长 id、菜单和弹层贴着窗口边缘弹出、对话框比窗口高 | 每种都放到几百条 |
| Terminal | `kit_term`：喂一段固定的 VT 字节（颜色、宽字符、光标、滚动区） | 内置的字节串 |
| Editor | `kit_editor`：一个 C 文件和一个 Markdown 文件，带折叠、多光标、查找高亮、补全列表 | 内置文本，经 `kit_editor_host` 交给编辑器 |

托盘（`tray.h`）不进 gallery：它画在系统菜单栏里，无头截不到，交互式程序里也不该去动系统托盘。

## gallery 的 host（KG3）

`kit_host` 准备两套，gallery 的侧栏可以切换，截图两套都拍：

- **空 host**：不调 `kit_set_host`，全部走 YKit 的默认值，包括 YKit 自己文案里的词（KG8），用来检查库的边界。这一套截图里，要是出现画了一半、空白或崩溃，就是部件还依赖着应用。
- **gallery host**：`reset`、`elapsed`、`count` 用 gallery 自己的 `.ftl` 覆盖（演示应用怎么换掉 YKit 的词）；`keys`、`tip` 给一套可以认出来的快捷键（`⌘K`、`Ctrl+K`）。`brand` / `has_brand` 只认 `"demo"` 一个名字，画一个带首字母的圆角方块，不带任何厂商的标志。`syntax` 给一套简单的配色。

ycode 自己的 host（`ui/look/kithost.c`）不搬进 gallery。ycode 的文字、厂商标志、语法配色是 ycode 的东西，由 ycode 的 shot-diff 去测。

## 截图和比对（KG4）

`ykit_shots <输出目录>`：

- 组合：每页 × {Night, Day} × {空 host, gallery host} × {1240x820, 900x700}，都是 2x，语言用 en-US。Stress 页再加一个 600x400。
- 语言另外拍一组，不和上面全部相乘：每页 × {zh-CN, en-XA, ar-XB}，只拍 Night、gallery host、900x700。伪语言（KG8）放在最窄的尺寸上拍，最容易看出被撑破或被截掉的文字。
- 每张图跑固定帧数（默认 30 帧，每帧 dt 1/60），`kit_motion_enable(false)`，鼠标离开窗口。要拍 hover、菜单展开、对话框打开这类状态时，照 CUI 的 `screenshots.c` 写 `interact(ui, frame, g)`，在固定的帧上发输入。
- 要拍动画中间的某一刻时，用 `kit_motion_freeze(at)`。至少要有 fold、segmented 滑块、对话框淡入各一张，用来检查“开合和切换一律有动画”。
- 文件名：`<页>-<theme>-<host>-<尺寸>[-<状态>].png`，全部小写。
- 每张图在 stdout 打一行：顶点数、构建 + 布局 + 绘制的耗时。顺便当作每页的微基准（LB8：库里只放微基准）。

`tools/shot-diff.sh`（YKit 自己的）：

- `capture <目录> [ykit_shots]`：拍全部（第 4 步做完是 234 张，Release 下约 28 s）。
- `compare <a> <b>`：逐字节比较，不同的图在 `<b>/diff/` 里出差分图（Python 有 PIL 时）。
- 用法：改动前在基线提交上 capture 一次，改动后再 capture 一次，然后 compare。**纯重构必须零差异**；改了外观的提交要在说明里写明哪些页变了。

字体由 CUI 内嵌（`CUI_DEFAULT_FONTS`：Inter、Geist、Lucide），不读系统字体，所以同一台机器上的结果是稳定的。不同平台之间不承诺逐字节一致，CI 只在同一个平台上和基线比。

## fuzz（KG5）

`ykit_fuzz [帧数] [种子]`：照 CUI 的 `fuzz_gallery.c` 写，在 ASan/UBSan 下对 gallery 随机发鼠标移动和按键、滚动、键盘、文字输入（含多字节 UTF-8、emoji、CJK）、粘贴、改窗口尺寸，每隔一段帧数随机换一次页、主题和 host。

- 重点盯这几样：split 拖到边界之外、stack 拖动、树的展开和折叠、菜单键盘导航到两端、composer 的浮动列表在输入中途弹出和关闭、对话框在窗口缩小时的滚动区。
- 随机切换时也切语言，包括伪语言和 RTL。
- 默认跑 20000 帧。YKit 的 `tools/check.sh` 跑短的一轮（2000 帧，固定种子），CI 跑长的。
- 这里测的是交互状态机，不是外部输入解析，所以不进 ycode 的 `tools/fuzz.sh` 语料体系，也不需要语料目录。

## 和 ycode 测试的分工（KG6）

| 改了什么 | 跑什么 |
|---|---|
| 只改 YKit 内部（重构、修部件的 bug） | YKit 的 `shot-diff.sh` 和 `ykit_fuzz` 短跑；ycode 和 YRemote 只编译一下，确认接口没破 |
| 改了 YKit 的接口或外观 | 上面这些，再加 ycode 的 `ycode_unit` 和受影响的自测；外观变了还要看 ycode 的 shot-diff |
| 改了 ycode 的绑定层（`ui/` 里调 kit 的地方）或布局预设 | ycode 的 shot-diff，和现在一样 |

CLAUDE.md 里“纯重构要 `tools/shot-diff.sh` 截图逐字节一致”这句，等 gallery 做好后改成：YKit 内部的纯重构用 YKit 的 shot-diff，ycode 的绑定层用 ycode 的 shot-diff。在那之前，规则不变。

## 维护规矩（KG7）

- **新部件和新的公开函数，同一个提交里要加进 gallery 的某一页。** YKit 的 `CLAUDE.md`（LB8 要带的）写明这一条。`tools/check.sh` 检查每个公开的 `kit_*` 函数在 `examples/` 里至少出现一次，例外（`kit_set_host`、托盘、测试用的 `*_test_*`）登记在脚本里。
- 假数据都放在 `gallery_data.c`，用固定的种子生成，不用 `rand()`、时间和环境变量。
- gallery 自己也要守 ycode 的界面规则：长列表虚拟化（500 行的那几页本身就是在测这一点）、`kit_dialog` 不超出窗口、文字截断用 `yb_snprintf` 或 `kit_fit_text`。gallery 不依赖 ybase 时用 CUI 的等价函数，不直接用 `snprintf` 写定长缓冲。
- `CHANGELOG.md` 不用为 gallery 的改动记条目，它不是接口（`ykit/i18n.h` 是接口，它的改动照常记）。
- gallery 的界面上不写英文字面量，和 ycode 的规则一样，文字都从 `gallery.ftl` 取。假数据本身（文件名、命令、消息正文）不算界面文字，可以写在 `gallery_data.c` 里。

## 国际化（KG8）

一个桌面界面框架的国际化，不只是“能换一张字符串表”，至少要管到这几样：消息和变量、复数、语言的选择和回退、框架自己的词、文字变长和变方向时布局不坏，还要有办法在开发时就看出问题。下面按这个顺序写。

### 放在哪儿

运行时和生成器都放进 YKit，不放进 ybase。
- 它们服务的是界面文字。core 发给界面的是消息 id（`YC_T("core-…")`），翻译在客户端做（R5：语言归客户端）。
- 手机端只用 `.ftl` 和解析器，生成系统自己的字符串文件，不需要 C 的运行时。它的 `gen-mobile-strings.py` 改成 import YKit 的 `tools/gen-i18n.py`（路径换一下）。
- YRemote 也链 YKit，以后可以把手写的 `strings.c` 换成同一套（不在这份设计的范围里，见“待定”）。

这会改动 LB3 的“库里不放界面文字”。改成：**YKit 带它自己部件的文字（多种语言），应用的文字归应用；应用可以经 `kit_host` 覆盖 YKit 的词。**`libs.md` 同步改。

### 语言归程序（2026-12-22 用户定）

**有哪些语言、现在用哪种，都由程序决定，YKit 不规定。** 做法照前端：程序有自己的 i18n 和语言列表，组件库只给它自己部件的语言包，程序选了组件库没有的语言时，组件库的词退回英文；程序也可以给组件库补一份语言包。第 1 步做成的“全程序一张语言表（YKit 的 `src/i18n/locales.txt`、`KIT_LOCALE_*`）”是错的，改成下面这样（YKit 0.14.0）：

- **按标签找，不按下标。** 每份目录自己带它有的语言：`{ 标签, 复数规则组, 方向, 表 }` 的数组，由生成器按它自己的 `locales/<标签>/` 目录列出，彼此不必一致。没有全局的语言枚举，也没有 `KIT_TR_LOCALES`。
- **程序设语言用标签**：`kit_tr_set_locale("zh-CN")`。每份目录在换语言后（`kit_tr_epoch` 变了）各自解析一次，用哪张表：标签完全相同 → 同一种语言（第一段相同：zh-TW 用 zh-CN）→ en-US。解析的结果按 epoch 缓存，查一条仍然是数组下标。
- **退回英文时，复数也按英文算。** 复数规则组跟着表走（每张表记着自己的组），不跟着程序当前的语言走。
- **程序可以给 YKit 补语言包**：程序在自己的 `.ftl` 里写 YKit 的词（id 照 YKit 的 en-US），生成器的 `--for <别的目录的 en-US>` 生成一张给那份目录用的表，程序启动时 `kit_tr_add_pack(&kit_tr_kit, &pack)` 登记。程序的包优先于 YKit 自带的同一种语言。每份目录最多登记 `KIT_TR_PACKS_MAX` 份，满了返回 false。程序也可以只覆盖某几条：包里缺的条目照旧回退。
- **复数规则组和方向是语言本身的属性**，放在生成器的一张数据表里（按第一段：en、de……→ one-other；zh、ja、ko → other；ar、he、fa、ur → rtl），生成时写进每张表。表里没有的语言，生成器报错并说明加到哪里。运行时只认规则组（`kit_plural`），加一组要同时加测试。
- **语言列表、语言的名字、设置里的“语言”项都是程序的。** YKit 不再提供 `kit_tr_native_name`、`kit_tr_locales`；程序要列出能选的语言，就列它自己目录里的（`kit_tr_catalog.langs`），名字写在它自己的 `.ftl` 里（每种语言一条 `language-name`）。`kit_tr_match` 留作工具函数：给一个系统的标签和一组候选，挑最接近的。
- **方向**：`kit_tr_rtl(&catalog)` 说程序的目录当前解析到的那张表是不是从右往左，程序据此设根容器的方向。
- **伪语言也按目录生成**：生成器的 `--pseudo`，为这份目录加上 en-XA、ar-XB 两张表。YKit 自己的目录在 `YKIT_PSEUDO_LOCALES` 时带，程序的目录由它自己决定，不再需要 PUBLIC 的 `KIT_TR_PSEUDO`，两边也不必一致。
- **YKit 自己的目录是它内部的**，程序看到的只是“YKit 现在说的是哪种语言”（`kit_tr_lang_of(&kit_tr_kit)`：gallery 的 Language 页显示它，程序选了 YKit 没有的语言时能看出来）。

对 ycode 的影响：ycode 的语言列表（en-US、zh-CN）、设置里的语言项、语言的名字都留在 ycode。以后 ycode 加日语，只加 ycode 自己的 `ja-JP/`；YKit 没有日语时它的词显示英文，要日语就在 ycode 里补一份 YKit 的包，或者给 YKit 提交一份 `ja-JP/kit.ftl`。

### 运行时：`ykit/i18n.h`

从 ycode 的 `src/ui/lang/tr.c` 挪过来，改成能同时装多份目录（下面是草案，做成的样子见“第 1 步做成的样子”）：

```c
typedef struct {                       /* 一份目录：由 gen-i18n.py 生成，静态数据 */
    const char *const *names;          /* 排好序的 id，kit_tr_find 二分查找 */
    const unsigned char *kinds;
    const char *const *const *tables;  /* [语言] → [id] → 模式；某种语言缺的那条为 NULL */
    int count;
} kit_tr_catalog;

typedef struct { const char *name; const char *s; long long n; } kit_targ;   /* TS / TN 照旧 */

const char *kit_tr(const kit_tr_catalog *c, int id);
const char *kit_tr_fmt(char *out, size_t cap, const kit_tr_catalog *c, int id, int nargs, const kit_targ *args);
const char *kit_tr_rot(const kit_tr_catalog *c, int id, int nargs, const kit_targ *args);

int  kit_tr_locales(void);                                /* 有几种语言 */
const char *kit_tr_tag(int locale);                       /* "en-US" */
const char *kit_tr_native_name(int locale);               /* "简体中文"：用那种语言自己的写法 */
int  kit_tr_match(const char *tag);                       /* "zh-Hans-CN"、"en_GB.UTF-8" → 一种语言；没有 -1 */
void kit_tr_set_locale(int locale);                       /* 换语言（CUI 的词：每帧 kit_tr_cui_strings(ui)） */
int  kit_tr_locale(void);
unsigned kit_tr_epoch(void);                              /* 每换一次语言加一：按文字缓存的东西拿它做键的一部分 */
```

- **语言表由生成器给出，不写死在 C 里。** 现在的 `YC_TR_EN_US`、`YC_TR_ZH_CN` 两个枚举，换成生成器按 `locales/` 下的目录列出（加一种语言就是加一个目录，`tags`、`native_name` 和复数规则也在生成的表里）。所有目录共用同一张语言表；某份目录缺一种语言时，那种语言下它整份回退到 en-US。
- **复数规则**：生成器按语言写出 CLDR 的规则（one、few、many、other……），运行时按数选一类。现在只有 en（one、other）和 zh（other），规则表要能扩展到俄语、阿拉伯语那样的六类，但只有真的加了那种语言才生成。
- **回退的顺序**：当前语言的这一条 → en-US 的这一条 → id 本身。和现在一样。
- **约束和现在一样**：查一条是数组下标；只带 `$platform` 的消息每种语言格式化一次留着；每帧不分配；只在 UI 线程用。轮换缓冲照旧是 32 个 × 512 字节，满了覆盖最旧的（常量写在头文件里）。截断不切在字符中间（现在的 `put` 已经这样做）。
- **出处**：`tr.c`、`gen-i18n.py` 和 zh-CN 设置项的中文措辞借鉴了 Winc 的 crates/winc-i18n（`ad6d8bf`，Apache-2.0）。挪进 YKit 时把文件开头的说明带过去，并写进 YKit 的 `NOTICE`；ycode 的 `NOTICE` 里那一条改成指向 YKit。

### YKit 自己的词

放在 `src/i18n/locales/<语言>/kit.ftl`，生成的 id 带 `KIT_TR_` 前缀，和应用的 `TR_` 不会撞：
- 现在经 `kit_host` 要的：设置行的“重置”、时长、折叠区的计数。`kit_host` 的这几个回调保留，改成覆盖：给了就用应用的，没给就用 YKit 自己的，不再是英文。
- 现在写死的：主题名“Night”“Day”、终端的“Starting”。
- CUI 的词：`cui_strings` 的全部（日历、Markdown、diff、文件浏览器），以及 ycode 现在的 `kit_month_short`。ycode 的 `cuistrings.c` 和它在 `.ftl` 里的 `cal-*` 等条目一起挪进 YKit；`kit_tr_set_locale` 用当前语言填一份 `cui_strings` 交给 `cui_set_strings`，应用不用再自己去管 CUI 的词。
- 不进来的：快捷键的文字（`keys`、`tip`）和厂商标志，这些是应用的东西。K / M / B（`kit_count_text`）不随语言变，这是 ycode 的规则（中文里也写 `105K`）。

### 生成器：`tools/gen-i18n.py`

挪进 YKit，加参数，让每份目录各自生成：

```
gen-i18n.py --src src/i18n/locales --out src/i18n --prefix KIT_TR_ --name kit         YKit 自己的
gen-i18n.py --src src/ui/lang/locales --out src/ui/lang --prefix TR_ --name yc         ycode 的
gen-i18n.py ... --check                                                               不一样就失败
```

- Fluent 子集的写法和检查都不变：en-US 是源头；别的语言可以缺某条，但不能多出英文没有的那条，也不能用英文那条没有的变量。
- 新加一项检查：在同一个程序里登记的各份目录，id 不能重名（`--also <另一份的 src>`）。
- 伪语言由生成器从 en-US 直接生成，不用手写 `.ftl`，也不进发布版的语言列表：
  - **en-XA（加长）**：每条变成 `[Ŝéţţîñĝš ţîţļé ·····]`，字母换成带附加符号的、长度加 40%、两头加方括号。被截掉的、被撑破的、拼接出来的（方括号断在中间）、还是英文字面量的（没被替换）都一眼能看出来。
  - **ar-XB（从右往左）**：文字前后包上 RLM 和 RLE / PDF，`kit_tr_set_locale` 同时把 CUI 的方向设成 RTL（`cui_ctx_desc.direction`、CUI 已有的 RTL 布局）。用来检查部件在 RTL 下的镜像。
  - 只在 `YKIT_PSEUDO_LOCALES` 打开的构建里出现（gallery 和测试打开，ycode、YRemote 的发布版关闭）。

### 第 1 步做成的样子（2026-12-21，YKit 0.13.0）

其中关于语言表的几条（`locales.txt` 是全程序的语言表、`KIT_LOCALE_*`、PUBLIC 的 `KIT_TR_PSEUDO`）已被上面的“语言归程序”取代，0.14.0 改掉。和上面的草案相比，有这几处是实现时定下的：
- **目录自己带缓存，不登记。** 不做 `kit_tr_add`：生成的 `kit_tr_catalog` 里带一个 `cache`（`KIT_TR_LOCALES × count` 个指针，只带 `$platform` 的消息第一次用时格式化后放进去），调用时直接传目录的地址，不需要全局登记表。id 重名由生成器的 `--also` 查。
- **换语言不带 `cui_ctx`。** `kit_tr_set_locale(int)` 只换语言、`kit_tr_epoch` 加一；CUI 的词由 `kit_tr_cui_strings(ui)` 每帧给每个上下文设一次（照 ycode 现在的 `kit_cui_strings`，语言没变时只是一次赋值），一个程序有几个窗口也不用另外管。
- **方向由程序设。** CUI 的方向只在 `cui_create` 时给（`cui_ctx_desc.direction`），没有运行中切换的接口，所以 `kit_tr_set_locale` 不去改它：程序看 `kit_tr_rtl()`，在根容器上设 `CUI_DIRECTION_RTL`。gallery 的 ar-XB 照这样做。
- **复数规则写在 C 里，按“规则组”选。** `src/i18n/locales.txt` 每种语言写一个规则组的名字（现在只有 `one-other`、`other`），`kit_tr_plural_category` 按组判断。加一种需要别的规则的语言时，在 `kit_plural` 里加一组，并在 `test_i18n.c` 里测。
- **语言表是 YKit 的一个文件。** `src/i18n/locales.txt`（标签、规则组、方向、自称），生成器从它写出 `include/ykit/i18n_locales.h`（`KIT_LOCALE_*`、`KIT_TR_LOCALES`）和语言信息表；每份目录按这个顺序排，没有某种语言的整份留 NULL（回退到英文），有了表里没有的语言就报错。
- **伪语言的开关是 CMake 的 `YKIT_PSEUDO_LOCALES`**（YKit 单独构建时默认打开，作为 submodule 时关闭），它给 `ykit` 加上 PUBLIC 的 `KIT_TR_PSEUDO=1`，所以同一个程序里的所有目录是一致的。ycode 的整份目录加上伪语言后，表从 0.3 MB 变成 0.8 MB，所以发布版不带。
- **伪语言保留 CUI 的格式符。** `%d`、`%M`、`%Y`（`cui_strings` 里由 CUI 替换的那几个）不加重音、不翻转。
- **YKit 的 id 以 `kit-` 开头**，枚举去掉这个前缀（`kit-reset` → `KIT_TR_reset`，生成器的 `--drop`），和程序的 id 不会撞。这份目录是 YKit 内部的（`src/i18n/kit_tr_ids.h` 不在 `include/`），程序只用 `kit_tr_cui_strings`、`kit_tr_month_short`、`kit_theme_label` 这类函数。
- **YKit 能单独构建和测试**：顶层时找相邻的 CUI（`YKIT_CUI_DIR`，默认 `../cui`），`YKIT_BUILD_TESTS` 打开 `tests/`：`test_i18n.c`（144 项，没有伪语言时 132 项）和 `test_gen_i18n.py`（生成器该拒绝的输入，以及两份目录是不是最新的），都在 `ctest` 里。

### 1b 做成的样子（2026-12-22，YKit 0.14.0）

照“语言归程序”做了，接口在 `ykit/i18n.h`，变化列在 YKit 的 `CHANGELOG.md`。几处细节：
- 一份目录的可变部分是生成器给它的一个 `kit_tr_state`（解析出的表链、登记的包、留着的 `$platform` 文字），所以目录本身仍是 `const`，也不需要登记表。
- 解析出的是一条最多三张表的链：包 → 目录自己的 → en-US，同一级里包在前；“同一个标签”整级优先于“同一种语言”。登记包会让 epoch 加一，也会清掉留着的文字。
- 包按名字对上目录的 id，所以 YKit 加了或去掉了词，程序旧的包照样能用（多出来的名字忽略，一个都对不上时 `kit_tr_add_pack` 返回 false）。
- `LANGS` 里现在有 en、de、nl、sv、da、nb、fi、it（one-other）和 zh、ja、ko（other）。fr、ru、pl、ar 这类规则不同的语言要先加规则组。
- 测试：`test_i18n.c` 181 项（YKit 没有伪语言时 180 项），包括程序有而 YKit 没有的 ja-JP、zh-TW 用 zh-CN、包的优先和部分覆盖、包满；`test_gen_i18n.py` 21 项。ycode 的整份文案用新生成器生成并编译通过。

### 布局要扛住的

这几条写进 YKit 的 `CLAUDE.md`，gallery 的伪语言截图用来检查：
- 按钮、chip、标签、菜单项的宽度跟文字走，不写死宽度；放不下时用 `kit_fit_text` 截断，悬停看全文。
- 不拼接句子：一句话就是一条消息，变量写在消息里面（`{ $n } files`），不在 C 里把几段翻译接起来。词序在不同语言里不一样。
- 不按字节数估算宽度，一律量出来；CJK 和组合字符的宽度都靠 CUI 的排版。
- 图标里的箭头、进度方向、左右分栏在 RTL 下要镜像，这是 CUI 的 RTL 已经做的；YKit 自己画的部分（`kit_painted`、stroke 图标）也要按方向翻转，没翻的在 ar-XB 的截图里能看出来。

### ycode 怎么换过去

- `src/ui/lang/tr.c` 变成薄的一层：`TR` / `TRF` / `TRS` 宏照旧，展开成 `kit_tr*(&yc_catalog, …)`，ycode 现有的近 2000 处调用（`src/ui` 里 1915 处）一处都不用改。`yc_tr_core`（core 发来的带标记的文字）是 ycode 协议的东西，留在 ycode。
- 设置里的“语言”改用 `kit_tr_locales` / `kit_tr_native_name` 列出来；`src/ui/look/cuistrings.c` 删掉，挪进 YKit 的那些条目从 ycode 的 `.ftl` 里删掉（同一个 id 只在一份目录里）。
- `tests/run.sh` 的 `gen-i18n.py --check` 改成调 YKit 的生成器。
- CLAUDE.md 选型表里“界面文字”那一行改成：YKit 的 Fluent 子集（`ykit/i18n.h`），ycode 的文案在 `src/ui/lang/locales/`。
- 换完要做到：ycode 的 shot-diff 在 en-US 和 zh-CN 下都零差异（设置页的语言列表除外，如果顺序变了要写明）。

### 第 2 步做成的样子（2026-12-22，YKit 0.14.1）

- **实现换成 YKit 的，语言和文案留在 ycode。** `src/ui/lang/tr.c` 只剩 ycode 的语言表（`YC_TR_EN_US`、`YC_TR_ZH_CN` 对应的标签和自称）、`yc_tr_core`（core 发来的带标记的文字），其余转给 `kit_tr*(&kit_tr_yc, …)`；`TR` / `TRF` / `TRS` 和 `yc_tr_*` 的接口不变，调用处一处没改。`yc_tr_set_locale` 同时设 YKit 的语言（`kit_tr_set_locale`），所以 YKit 的词跟着走。
- `tools/gen-i18n.py` 变成一层包装：带着 ycode 的参数（`--skip mobile.ftl`、`--also` YKit 的目录）调 YKit 的生成器，并把解析器（`parse_file`、`Pattern`、`FtlError`、`SOURCE`、`LANG`、`LOCALES`）照旧给 `gen-mobile-strings.py`。手机的 `strings.json` 重新生成后不变。
- **挪给 YKit 的 52 条**（每种语言）：`cal-*`（日历）、`md-details`、`git-unchanged-line(s)`、`files-back` 到 `files-empty`（文件浏览器）、`settings-reset`、`threads-waiting-count`、`threads-review-count`。挪之前查过：除了 `cuistrings.c` 和 `kithost.c`，源码、测试、手机、脚本里都没有别处用。`src/ui/look/cuistrings.c` 删掉，`main.c` 每帧改调 `kit_tr_cui_strings`，用量页的月份改用 `kit_tr_month_short`。
- **留在 ycode 的**：`status-elapsed`、`sidebar-running`（ycode 自己的状态栏和侧栏也用，`kit_host` 照旧覆盖）、`settings-look-builtin-*`（设置页自己的写法）。为此 YKit 的 `kit_host.count` 改成可以只管几种：ycode 只给“运行中”，“等你”和“待验收”是 YKit 的（什么都没写就用 YKit 的）。
- **托盘**：`src/ui/tray/` 在常驻进程里，不能碰 CUI，而它用 `ui/lang/`。所以 `ykit/i18n.h` 不再 include CUI（`kit_tr_cui_strings` 收 `struct cui_ctx *`），生成的表改成 `#include <ykit/i18n.h>`（分层检查只认尖括号形式的库头文件）。
- 验证：`ycode_unit` 5739 项全过（少了的正好是挪走的 52 条，每条一项）；`check-deps.sh`、`gen-i18n.py --check`、`gen-mobile-strings.py --check` 通过；YKit 两种构建的 `ctest` 通过（`test_i18n.c` 184 项）；shot-diff 在 en-US 和 zh-CN 下各 33 张和改动前比；结果 en-US、zh-CN 各 33 张逐字节一致。另外几个用到挪走的词的自测（设置、文件选择、用量统计、diff 并排、Markdown 的 HTML）在两种语言下用新旧两个程序各跑一次：文件浏览器的词（筛选、名称、修改日期）新旧一样，截图的差别只在路径里的目录名和文件的修改时间，以及共用开头几张里动画、计时带来的小块（这些自测不像 shot-diff 那样关动画、等画面静止）。

### 第 3 步做成的样子（2026-12-22，YKit 0.15.0）

- **结构**：`examples/` 里 `gallery_ui.c`（框架、设置、gallery 的 `kit_host`）、`gallery_pages.c`（十一页）编成库 `ykit_gallery_ui`，交互式的 `ykit_gallery`（`gallery.c`）和 `tests/shots.c` 共用；`YKIT_BUILD_EXAMPLES` 在 YKit 单独构建时打开。gallery 的词是它自己的目录（`examples/locales`：en-US、zh-CN，ja-JP 故意只翻了一部分）和给 YKit 的包（`examples/kitpack/ja-JP`：YKit 的几个词），照程序的方式接入，`examples/gen.sh` 生成，`ctest` 查是不是最新的。界面上没有英文字面量；色板的名字（`frame_bg`）是标识符，按数据算。
- **中文和日文要一个 CJK 字体**：CUI 内嵌的字体没有汉字。gallery 读系统的（macOS 的 Hiragino Sans GB，Windows 的雅黑，Linux 的 Noto CJK）做所有角色的回退；没有就是方块，截图里看得出来。
- **截图**：154 张。每页 × Night/Day × 两套 host × 1240x820/900x700（88 张），每页 × zh-CN/ja-JP/en-XA/ar-XB（44 张），打开的状态（菜单、选择框、200 项的长菜单、两种对话框、模态面板、弹层、日期范围；长菜单、长对话框和模态面板也在 600x400 下拍）× en-US/zh-CN（22 张）。Release 下全部约 15 s，同一台机器上两次逐字节一致；ASan 的调试构建要 5 分钟多，所以 `ctest` 只拍 Language 页做冒烟，全部用 `tools/shot-diff.sh`（capture、compare、base：在另一个提交的 worktree 里拍）。日期范围的日历按系统日期标出“今天”，所以比较的两边要同一天拍。
- **gallery 第一轮就找出来的问题**：
  - **YKit 的 bug（已修）**：stroke 图标的遮罩缓存是所有 `cui_ctx` 共用的一张表，第二个上下文（另一个窗口、测试的下一张图）画的是第一个上下文的纹理（软件渲染下是实心方块），淘汰时还会用错误的上下文去销毁。改成每项记下它的上下文，`kit_look_install` 时忘掉落在同一地址上的旧项（释放后的地址会被下一个上下文用上）；`tests/test_contexts.c` 在旧代码上失败、修后通过。ycode 只有一个上下文，不受影响（shot-diff 对比见提交说明）。
  - **伪语言本身**：en-XA 原来用了 Ƒ、Ɓ、Ḿ、Ṽ 这类少见字母，CUI 的字体里没有，画出来是空的；改成只用 Latin-1 和 Latin Extended-A。ar-XB 原来给每个词包 U+202E…U+202C，CUI 把它们当成各自的段排，一行字被拉散；改成每段文字前后加 U+200F，文字照常可读，测的是布局的镜像。
  - **gallery 自己**：没每帧调 `kit_tr_cui_strings`（日历在中文下还是英文）；页头一行放不下长语言（日文、en-XA 的标签被逐字折行），改成标题单独一行、控件一行可换行、标签不折行；`kit_fold_end` 只能在 `kit_fold_begin` 返回 true 之后调；`kit_group` 的 `box` 默认是 0（“部分选中”），不要勾选框时给 `KIT_NO_BOX`。
- **记下、留到以后修的（YKit 在 RTL 下）**：ar-XB 的截图里，YKit 自己画的部分没有镜像：面包屑（`kit_breadcrumb`，顺序和 › 的方向都没变）、分段控件（`kit_segmented` 的段仍从左往右排）。其余用 CUI 布局的部分都镜像了（侧栏到了右边，行里的文字和控件对调）。这些放到第 4 步一起看（那时还有 split、tree、tabs 这些自己画的部件）。

### 第 4 步做成的样子（2026-12-22，YKit 0.16.0）

- **五页**（`examples/gallery_pages2.c`）：Data（列表卡片、JSON、一张做出来的图、文件浏览器（500 个假条目，经 `cui_file_list_fn`）、方块和 Dock、头像），Layout（能开合、能拖宽的 split；一列里的三种区块：带计数的折叠区、能拖高的标题区、占满剩下的），Workbench（300 行的树和 20 个标签，都只构建看得见的；Dock 的把手），Agent（各种工具行、消息卡片、请求卡片、输入框和它上面的 @ / 命令列表、工具栏的小按钮菜单），Stress（500 行长路径从中间省略、没处可断的 id、30 个按钮换行、贴着右边缘的 200 项选择）。
- **截图 234 张**，Release 下约 28 s：比第 3 步多了这五页的各种组合，长页面另拍一张 1240 宽的整页（Data、Layout、Agent、Stress；页面比窗口高，平常的截图只拍得到上半），输入框的三种浮层，Stress 在 600x400 下的整页和打开的长选择。Stress 在 600x400 下：路径都在行内截断，200 项的菜单不超出窗口、在自己里面滚。
- **`ykit_fuzz`**（`tests/fuzz_gallery.c`）：随机的指针、按键、文字（多字节、emoji、中文、阿拉伯文、RLM、组合符）、粘贴、滚动，每 400 帧换页，时不时换语言（含伪语言）、主题、host、开关动画，每 997 帧改窗口尺寸（320x240 到 1600x1100，有时 2x），每 50 帧用软件渲染画一次，也随机打开截图用的那些状态。ASan/UBSan 下 20000 帧 48 s，三个种子都干净；`ctest` 跑 2000 帧。
- **fuzz 第一轮找出的**：Layout 页的两个区块用同一个工具回调画 “+”，同一帧里两个可交互部件 id 相同（CUI 只在 stderr 打一行 “two interactive parts share id”）。回调改成按区块推自己的 id；`ctest` 的 `ykit_fuzz` 和截图冒烟测试遇到这行或 sanitizer 的报告就算失败（`FAIL_REGULAR_EXPRESSION`）。
- **RTL 修了两处，要 CUI 的新接口**：canvas 的绘制回调原来不知道自己是不是从右往左排的，YKit 自己画的部分没法镜像。CUI 加了 `cui_paint_rtl(ui)`（绘制回调里问：这个 canvas 是不是 RTL；`tests/paint_rtl.c`，CUI 的 `ctest` 除了已知的三项都过），YKit 用它改了面包屑（第一段在右边、› 朝左）和分段控件（第一段在右边；悬停和点中的是哪一段，按上一帧画时记下的方向从右边算）。
- **还没镜像的（记下，单独做一轮 RTL）**：树的行（缩进线、箭头、图标、文字都在左；程序的图标回调拿到的是左边的 x）、标签里面（图标在左、关闭在右）、Dock 的把手、开关的圆钮（开时仍在右）、步进器（− 数字 +）、工具行。树要改它和程序之间的约定（图标的位置），所以不放进这一步。
- **ycode 不受影响**：ycode 只有从左往右的语言，分段控件和面包屑在 LTR 下画法不变；`ycode_unit`、`check-deps.sh` 通过，shot-diff 结果见提交说明。

### 第 5 步做成的样子（2026-12-22，YKit 0.17.0）

- **终端和编辑器两页**：YKit 单独构建时也能带上它们。`cmake/deps.cmake` 找 CUI、ybase 和 ybase 要的 C 库：在 ycode 的检出里用旁边的（`../cui`、`../ybase`、`../libuv`、`../libghostty-vt`……），别处用 `tools/fetch-deps.sh` 照 `deps.lock` 取到 `build/deps/third_party` 的（布局和 ycode 的 `third_party/` 一样）。找不到 ybase 就不建这两页，页面上说明缺什么（`YKIT_WITH_BASE`）。gallery 带 ybase 时自己定义 `YB_APP`。终端页喂一段固定的字节（颜色、样式、中日文宽字符、256 色）；编辑器页经 gallery 自己的 `kit_editor_host` 打开两个做出来的文件（C 和 Markdown）。截图里编辑器页每帧之间给分析线程一点时间，两次截图逐字节一致。截图共 258 张，Release 下约 35 s。
- **覆盖检查**（`tools/coverage.py`）：部件头文件（`kit.h`、`look.h`、split、stack、tree、tabs、dockbar、toolrow、msgcard、askcard、composer、tilefx）里的每个函数都要在 gallery 或测试里用到（调用、作为回调、或经它的宏），不是部件的列在脚本里并写原因（测试钩子、动画时钟和颜色计算、程序的设置、排版时算尺寸的小函数）。第一次跑缺了 20 个，都加进了 gallery。终端、编辑器、托盘、i18n、主题不在检查里（它们有自己的测试，大部分函数是程序的接线）。
- **`tools/check.sh`**：依赖、ASan/UBSan 构建、`ctest`、文字表、覆盖、规则（不 include 程序的头文件、源码里不写程序的名字）、Release 下全部截图、长的 fuzz。**YKit 的 `CLAUDE.md`**：语言和许可证、依赖、不认识程序、语言归程序和 RTL 的规则、从 ycode 继承的约束（加了两条：每个可交互部件的 id 在一帧里不重复；纹理属于它的上下文）、gallery 和测试、改它的流程。
- **CI**（`.github/workflows/ci.yml`）：macOS 和 Linux 用取来的依赖构建（ASan/UBSan）并跑 `ctest`、文字表、覆盖；macOS 上把 gallery 的截图和基线比（PR 的 merge-base，push 的上一个提交，都现拍）：PR 遇到不同就失败，push 只报告，两种情况都上传差分图。Windows 还没接。CI 头三次运行：第一次 Linux 链接失败（GNU ld 按顺序只读一遍静态库，gallery 的 `YB_APP` 放在库里取不到：改成编进每个程序，0.17.1），第二次 Linux 的 LeakSanitizer 报出 `test_contexts.c` 留着的那个上下文的渲染器没释放（测试的错，已改），第三次 macOS 和 Linux 的构建、`ctest` 都通过；截图那一项在第一次跑通并完成了和基线的比较，后两次 GitHub 没分到 macOS 的机器（“not acquired by Runner”），不是我们的问题。
- **这一步又找出的问题**：
  - `kit_card_body` 里的选区和 Markdown 用固定 id（`"sel"`、`"md"`），一帧里两个正文就重复了（ycode 里一次只显示一个，没碰到）：改成放在正文自己的 id 下面。
  - CUI 的两个月的日期范围：按“上一月”的那一帧，第一个月的箭头当场改了显示的月份，第二个月按改过的值算，两个月显示成同一个月（每天出现两次、同一个 id，画面闪一下）。CUI 改成在构建前读一次。fuzz 的种子 99 找到的；靠给 fuzz 加的“每次换页说一声”（`YKIT_FUZZ_SAY`）和在那一帧拍一张图定位。
  - `ykit/editor_host.h` 用了 `yb_link` 却没 include 定义它的头文件（ycode 一直先 include 了别的，没暴露）。
- **记下的后续**：编辑器的词（约 80 条，`editor-find` 这类）还是按名字向程序要，YKit 没带；应该像第 2 步对 CUI 的词那样挪进 YKit 的 `kit.ftl`。gallery 不加载 emoji 字体（终端页的 emoji 是空的），emoji 回退是程序的事。

## 步骤

| 步 | 内容 | 完成标准 |
|---|---|---|
| 1 | i18n 进 YKit：`ykit/i18n.h`、`src/i18n.c`、带参数的 `tools/gen-i18n.py`（含伪语言和 id 重名检查）、`kit.ftl`（en-US、zh-CN）、`kit_host` 的词改成覆盖、`kit_tr_set_locale` 接上 `cui_set_strings`；单元测试（复数、回退、截断、轮换缓冲、伪语言） | YKit 单独构建通过；单元测试通过；ycode 这时还没换过去，构建不受影响 |
| 1b | 语言归程序（YKit 0.14.0）：按标签解析、每张表带自己的复数规则组和方向、`kit_tr_add_pack` 和生成器的 `--for`、`--pseudo` 按目录；去掉全局的语言表和 `KIT_LOCALE_*` | `test_i18n.c` 加上：程序有、YKit 没有的语言（YKit 的词退回英文、复数按英文）；程序补的包优先、只补几条时其余回退；zh-TW 用 zh-CN；两份目录各自带不同的伪语言 |
| 2 | ycode 换到 YKit 的 i18n（KG8 的“ycode 怎么换过去”）、`gen-mobile-strings.py` 改 import 路径、两边的 `NOTICE` 和 CLAUDE.md 选型表 | ycode 的 shot-diff 在 en-US、zh-CN 下零差异；`ycode_unit` 和 `gen-i18n.py --check` 通过；手机的 `strings.json` 重新生成后不变 |
| 3 | gallery 骨架：CMake 选项、`gallery_ui.c`、`gallery.ftl`、两套 host、`ykit_shots`、`tools/shot-diff.sh`；Language、Look、Rows、Fields、Buttons、Controls、Settings、Menus、Overlays、Feedback、Charts 十一页 | shots 拍完全部组合，两次 capture 零差异；空 host 那套里没有画坏的页；en-XA 和 ar-XB 的截图里没有被截掉、撑破或没被替换的文字（发现的问题记下来，在这一步或下一步修） |
| 4 | Data、Layout、Workbench、Agent、Stress 五页，加上 `ykit_fuzz` | 小视口和多数据的截图看过，都符合“可视区域与尺寸”；fuzz 20000 帧在 ASan/UBSan 下干净 |
| 5 | Terminal、Editor 两页（按 CMake 开关编进）、`check.sh` 的公开函数覆盖检查、YKit 的 `CLAUDE.md`（含 KG8 的布局规则）、CI 接入（现拍基线）；改 ycode 的 CLAUDE.md 里 shot-diff 那句 | 覆盖检查通过（只有登记的例外）；CI 三个平台都跑 shots（各自在 merge-base 上现拍基线再比）和 fuzz 短跑 |

第 1 步约 600 行（大部分是挪过来的），第 3 步约 1k 行。第 1、3、4、5 步只在 YKit 里提交；第 2 步是 YKit 和 ycode 各一个提交（ycode 的提交写明 YKit 里改了什么），第 5 步再提交一次 ycode 的 submodule 指针。

## 待定

- YRemote 的 `strings.c` 什么时候换到 `ykit/i18n.h`。它现在是一张手写的 C 表，换过去以后就能用上复数、回退和伪语言。放到 YRemote 自己的计划里排。
- 第一批之外要加哪些语言。机制上加一个目录就行，但每加一种都要有人校对（YKit 的 `kit.ftl` 只有二三十条，ycode 的有两千多条）。复数规则表随语言一起生成。
