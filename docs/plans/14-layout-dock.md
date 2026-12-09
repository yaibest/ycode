# 第 14 批：布局拆层、工作台布局、项目 Dock

[计划总览](README.md) · 设计：[布局 = 组件 + 容器 + 预设](../design/product/layout-composition.md)、[工作台布局](../design/product/layout-bench.md)、[项目 Dock](../design/product/project-dock.md) · 调研和演示：[`research/ycode-项目Dock设计.html`](../../research/ycode-项目Dock设计.html)

**状态**：12-09 立项。用户定：先重构布局（A、C 截图逐像素不变），再做工作台和 Dock；C 保留且仍是默认布局；Dock 在 A 里可选（默认关）、工作台里必需、C 里没有。
- L0（12-09）：闸门过了。自测 `LAYOUTSHOTS` 加 `tools/shot-diff.sh`；三种窗口各 11 张，同一构建连拍两次 33 张逐字节一致，没有要剔除的场景（后来发现编辑器的光标会闪进一张图，LAYOUTSHOTS 改成光标常亮，同 PIXEL）。基线不放 `TERMTABS` 等场景的截图（它们有终端和在跑的会话，不确定），那些场景靠自己的数字断言兜底（`docs/testing.md`）。
- L1（12-09）：闸门过了。`src/ui/layout/`（`layout.h`、`presets.c`），35 处 `ui_layout_thread()` 换成 `ui_lay()` 的六个字段，函数删掉；A 的主卡片 `main_body` 导出为 `ui_ide_main`。33 张截图和基线逐字节一致；LAYOUTC、TERMC、SIDEBARBTN、TERMTABS、OPENFRAMES、SWITCHFRAMES 的结果行和 `run.sh` 要的一样；单元测试 3829 项通过。核代码时发现 A 的会话列表本来就只列当前项目，设计已更正。
- L2（12-09）：闸门过了。`src/ui/layout/split.c`：侧栏、终端（含最大化）、C 的页和面板（含窄时盖住、最大化）、抽屉、bot 页的面板都换成它；`chrome.c`、`threadpage.c`、`botpage.c` 里各自的分隔线、拖动和探针删掉（探针按 side 的 id 由容器给，旧的测试函数转过去）。33 张截图一致；LAYOUTC、TERMTABS（`taller=80`：经新分隔线拖动）、TERMC、SIDEBARBTN、BOTPAGE 两种窗口都和 `run.sh` 要的一样。基准：maxterm、maxpanel p95 18.9 ms（预算 20），scroll 0.75 ms；**type 4.1–4.3 ms 超了 4 ms 的预算，但同一时间交替测 L2 之前的构建是 4.5–4.9 ms**（本机负载 4.6，别的会话在跑），不是这一步引起的；**size 8.1 MB 超 8 MB**，`split.c.o` 7.9 KB、二进制只大 400 字节，也是之前就超了。这两项记下，不在这一批追。
- L3（12-09）：闸门过了。`src/ui/layout/stack.c`：区块的头部合成一个组件、两种样子（A 的折叠头：分隔线、箭头、计数、右侧按钮；C 的标题头），身体三种高度（自己的、填满、头部上沿拖动）。A 的 Bots 和会话、C 的 Bots 和会话都换成它，`sidebar.c` 的 `paint_threads_head` 和拖动删掉。33 张截图一致（C 的 Bots 卡片原来没有定高的外框，高度为 0 表示按内容）；SESSIONS（`open_h=1 closed_h=1`）、SIDEBARBTN、BOTPAGE（`card=1`）通过。
- L4（12-09）：闸门过了。组件的差别在 L1 之后都来自 `ui_lay()` 的字段，不另做参数（设计已注明，参数留到 B1、D5 真用到时）。`tools/check-deps.sh` 加了“谁都不问是哪个布局”的检查：把 L1 之前的 `tabs.c` 放进去时报出 8 处，现在的代码通过。代码没动，截图不用重拍。
- L5（12-09）：闸门过了。`src/ui/layout/tree.c`、`presets.c`：A、C 各是一棵 `static const` 的树，`ui_window` 只剩标题栏、树、状态栏；各部分的函数在 `chrome.c`（框架）、`sidebar.c`（A 的侧栏）、`threadpage.c`（C 的侧栏、页和面板）。**和设计不同**：容器状态不搬进按节点的表（约 250 处，大多是动作读写的开合标志；存档不变），理由写在设计的“容器的状态”。33 张截图一致；LAYOUTC、TERMTABS、TERMC、SIDEBARBTN、SESSIONS 通过。全量 `tests/run.sh` 约 27 分钟（本机负载高）：341 过、3 败，都是已知的：KEPT（第 8 组，`fresh_computed=3`，`ONLY=8` 单独重跑通过）、WTROW 两项（第 24 组，第 13 批收尾时也是这两项）。L 线完成。
- D1（12-09）：闸门过了。`core/projsum.c`、`EV_PROJECT_SUMMARY`、`CMD_THREAD_SEEN`、`CMD_PROJECT_MOVE`，schema 32（`seen_turn`）、33（`sort_order`、`icon`）；UI 的 `ui_project` 带上汇总、按顺序排、看到一轮的结束时告诉 core。单元测试（迁移从 schema 10 走到 33、顺序、图标、`seen_turn`，3835 项）通过；自测 PROJSUM（第 21 组）：启动时汇总已到、等你的计数和列表、待验收、完成未看、看过、第二个项目挪到前面再挪回去，都对；`ONLY=21` 通过；`tools/fuzz.sh replay` 通过。启动时随项目一起发，不多一次往返。**和设计不同**：计数不是线程变化时增量加减，而是把这个项目标脏、loop 这一轮结束时把它的线程走一遍（变化很频繁，合并后每轮最多一次；增量加减要在十几处状态变化的地方各改一次，容易漏）。
- D2（12-09）：闸门过了。`ui/kit/tilefx.c`（纯：状态优先级、第一次见到不播、1.5 s 内来回不播、表满时新的不记）和 `ui/kit/tile.c`（`kit_tile_prepare` / `kit_tile_paint`）。单元测试 `test_tilefx` 24 项；自测 TILES：浅色、深色各一张，每个换到下一个状态后 0.12 s 时都在播（`tiles-playing`），关掉动画后静止且图块没有要任何一帧（`quiet_when_off=1`）。持续的动画只在窗口在前时跑：运行环 30 fps、等你的呼吸 15 fps。
- D3（12-09）：闸门过了（帧时间留到 D5）。CUI 的 Dock 加了 `steady`、`max_width`、`scroll` 和项目的 `paint`，全为零时组件截图和改之前逐字节一致；CUI 测试 `test_dock_steady`（指针下最大、两侧对称、远处不变、指针不动时不再变、`max_width` 内缩小）通过，`ctest` 只有已知的三项失败（`cui_tests` 那 6 条是下拉选择的 ↓↵，行号随文件变了）；CHANGELOG、文档页、`README.ycode.md`、`docs/cui.md` 记了。`kit_dock_*` 包装在 `widgets.c`。**和设计不同**：放大不另写纯函数，用 CUI 里已有的（余弦落差、每个图标一个弹簧）加 `steady`，它的性质由 CUI 的测试覆盖；名字用 CUI 的提示，不另画跟随标签；滚动模式下不放大（CUI 原来窄时也不放大）。“60 个图块一帧 ≤ 0.3 ms”要接进状态栏才量得出，放到 D5 一起量。
- B1（12-09）：闸门过了。`PREF_LAYOUT` 第三个值 `bench`（设置、命令面板、两种语言的文字），`presets.c` 的工作台树：A 的侧栏原样（它本来就只列当前项目），C 的页和面板去掉抽屉；策略加 `sidebar_bar`、`project_list`（工作台的项目菜单不列项目）、`launcher`（只有 C）、`panel_auto`（面板空了就收起、页上的面板开关只在有东西时出现、“文件”按钮不重复出现）、`sidebar_floats_below`（窗口窄于 1000 时侧栏浮在内容上，点外面收起：`split` 的 `float_below`）。自测 LAYOUTBENCH 在 1400x900、1100x600、900x700 都通过，截图看过。**和设计不同**：左栏沿用 A 的排法（视图在上，Bots 和会话在下、会话区拖上沿），没有改成“会话在视图上面”（A 的会话区按上沿拖高，放到中间不顺手）；选中会话后浮起的侧栏不自动收起（点内容区收起）。看到但不属于这一步：A 的侧栏在 700 高的窗口里，空的 Bots 卡片和下面的“Threads”头重叠（L0 的基线 `ls-a-file` 900x700 就是这样），记进 `docs/known-issues.md`。
- D4（12-09）：闸门过了。`views/dock.c` 的 rail：设置 `PREF_DOCK_IDE`（关 / 侧边 / 底部 / 自动，默认关）、`PREF_DOCK_BENCH`（侧边 / 底部 / 自动，默认自动；设置页只显示当前布局那一项），A 和工作台的树最外层是“rail + 侧栏分栏”的一行（Dock 关着时 A 的 33 张截图照旧逐字节一致）。图块在滚动区里，只准备看得见的；当前项目旁一根竖条滑动；停 0.3 s 出悬停卡片（名字、汇总、等你和出错的会话，点了直接去）；右键菜单（新会话、移除项目）；拖动排序（别的让位，松手发 `CMD_PROJECT_MOVE`，松手那下不算点击）；末尾“＋”。点图块：有等你的会话进最早那个，否则同会话列表的项目行。自测 DOCK 在 1100x600、900x700 通过（60 个项目、只准备了看得见的、卡片、真的拖动、C 没有、A 关着没有、打开后有），截图看过。**和设计不同**：视野外有等你的项目时边缘的提示线没做（滚动区边缘要另画一层）；悬停卡片的“从一个图块移到下一个立即换内容”靠 CUI 的悬浮卡片本身。
- D5（12-09）：闸门过了。底部 Dock：状态栏正中的把手（每个项目一个点，有事的在前，最多 16 个、窄时 6 个，其余“+N”；在 Dock 关着时有项目开始等你，外面扩散一圈，只一次），停 0.12 s 打开（划过太快不开）、点一下开关、指针离开把手和 Dock 0.25 s 后关、Esc 关（CUI 的悬浮卡片）；Dock 是 `kit_dock`，宽不超过窗口，放不下时缩到 24 再横向滚动；点图块同 rail。快捷键 ⌘⌥0 打开底部 Dock、⌘⌥↓ 下一个等你的会话（跨项目轮流）、⌘⌥1–9 第几个项目（其他平台 Alt），都在 `keys.c`、可改，只在有 Dock 的布局里生效。自测 DOCK 加了底部：把手出现、停留后打开、61 个图块都在且不超出窗口、指针在 Dock 上不关、离开后关、自动模式随侧栏在 rail 和底部之间换；PROJSUM 加了把手恰好扩散一次。Dock 打开时 61 个图块构建一帧：Release 0.106 ms（预算 0.3），Debug+ASan 0.37–0.44 ms。A 的 33 张截图照旧一致，单元测试 3882 项通过。**和设计不同**：⌘⌥0 在 rail 模式下不把焦点给 rail（只开关底部 Dock）；Dock 里的键盘左右选择、两端停留自动滚动、渐隐边、名字标签下展开会话列表没做（名字用 CUI 的提示）；“当前项目”在 Dock 里也用图块外圈（小图块时收紧）。
- D6（12-09）：闸门过了。`RK_PROJECT_ICON`（core 在 IO 车道读、Wuffs 解码、缩到 64）：人选的图，否则文件夹里 `.ycode/icon.png`，否则固定候选表（`core/fs/files.c` 的 `PROJECT_ICONS`，12 个路径，不遍历目录），超过 2 MB 的跳过看下一个；`CMD_PROJECT_ICON` 设图、显示首字母（“-”）、重新从文件夹找（NULL）。UI 的纹理在 `look/pictures.c` 里单独一池（128 张、2 MB），不和文档的图片互相挤；“无图”时把旧纹理丢掉。rail 的右键菜单加了三项。自测 DOCK：dock-00 的 `assets/logo.png` 找到；dock-01 的 3 MB `logo.png` 跳过、用 `assets/icon.png`；纹理字节数大于 0、两张；设首字母后变成无图，再找又有。`tools/fuzz.sh replay` 通过；Release 下 Dock 打开（有图）一帧最长 0.224 ms。**和设计不同**：人选的图存它的完整路径，不复制进数据目录（复制要在 IO 车道排一个写任务，第一版先不做；图挪走了就回到首字母）；候选文件不监视，改了要重开或重新选“从文件夹里找图片”。
- 批结束（12-09）：全量 `tests/run.sh` 348 过、2 败，都是已知的第 24 组 WTROW（第 13 批收尾时也是这两项）；这一批新加的 PROJSUM、TILES、LAYOUTBENCH（两种窗口）、DOCK（两种窗口）都过。实现说明写进 `docs/ui.md` 三节、`docs/core.md`、`docs/testing.md`，CLAUDE.md 的界面规则加了“布局的差别写进预设”。本批结束。

## 目标

1. 布局拆成组件、容器、预设三层：分栏、区块栈这些容器的动画和窄窗口规则只写一份；组件不再判断“是哪个布局”。
2. 第三种布局“工作台”：左栏 Bots + 当前项目的会话 + 文件 / 搜索 / Git，主区对话 + 自动开合的编辑区。
3. 项目 Dock：侧边 rail 和底部放大式 Dock，按会话状态做动画，一眼看出哪个项目在等人。

## 参考：CUI 自带的 Dock

CUI 已有底部 Dock 组件 `cui_dock_begin` / `cui_dock_item_ex` / `cui_dock_separator` / `cui_dock_end`（`third_party/cui/include/cui/cui.h` 的 “Dock”，实现在 `third_party/cui/src/cui_motion.c`，组件截图场景在 `tests/component_shots.c`）。**底部 Dock 在它的基础上做，不另写一份**；rail 是竖排、不放大，用我们自己的 canvas。

它已经有的：每个图块一个弹簧做放大（余弦落差，半径 2.4 个图块，默认 1.55 倍）、按下回弹、悬停高亮、窄屏时缩小到放得下（最小 24，此时不放大）、运行中的小点、数量角标、悬停提示、键盘焦点。

和设计不同、要在 CUI 里改的（D3 步）：

| 差别 | 现在 | 要的（`project-dock.md`“放大”） |
|---|---|---|
| 放大的距离 | 按上一帧**放大后的**矩形量 | 按**未放大时的**位置量，避免大小和位置互相影响 |
| 宽度上限 | 按整个视口（`ui->vw`） | 按调用方给的最大宽度 |
| 放不下时 | 缩到 24 为止，再多就溢出 | 缩到 24 后横向滚动（滚轮、两端停留自动滚、渐隐边） |
| 图块内容 | CUI 图标名 + 底色 | 调用方的绘制回调（我们画首字母或图片、状态环、角标、一次性动画） |
| 名字 | 悬停提示 | 放大最多的图块上方的标签，跟着它移动 |
| 进入和离开 | 指针一出范围，目标立即变 1 | 悬停强度 h 自己也走弹簧，离开时一起缓回 |

这些改动对 CUI 本身也是改进，按 `third_party/cui/CLAUDE.md` 做：选项结构加字段（零值保持原行为）、`CHANGELOG.md` 一行、文档页和组件截图同一提交、`ctest`（整形开和关）、`README.ycode.md` 记一笔；ycode 这边的 `docs/cui.md` 记新接口。视图不直接用它：包成 `kit_dock`（`widgets.c`），`kit.h` 的例外清单不用动。

## 步骤和闸门

两条线：**L**（布局重构，然后工作台）和 **D**（Dock）。D1–D3 不依赖布局，可以和 L 交替做。

| 步 | 内容 | 设计 | 前置 | 闸门（全部满足才开下一步） |
|---|---|---|---|---|
| L0 | 基线：A、C 在 `1400x900`、`1100x600`、`900x700` 下、冻结时间的自测截图（`LAYOUTC`、`TERMTABS`、`OPENFRAMES`、`SWITCHFRAMES`、`SETTINGS`、`BOTPAGE` 等涉及框架的场景）存进 `tmp/layout-base/`；写 `tools/shot-diff.sh`（逐字节比，不同就出差分图） | composition“迁移步骤”0 | 无 | 同一构建连跑两次，截图逐字节一致（先确认截图本身是确定的；不一致的场景找出原因或从基线里去掉并写明） |
| L1 | 行为策略 `ui_layout`：35 处 `ui_layout_thread()` 改成按特征判断 | composition“行为策略” | L0 | 截图和基线一致；相关自测通过 |
| L2 | `split` 容器：先从 `threadpage.c` 抽出，再换 `botpage.c`、`ui_window` 的侧栏和终端、`drawer_split` | composition“split” | L1 | 每换一处：对应自测里的 `max_moved`、挤压帧数和跨度和之前一样；截图一致；`tests/bench.sh` 帧耗时项在噪声内 |
| L3 | `stack` 容器：换 A、C 的侧栏；区块头部合成一个 | composition“stack” | L2 | 截图一致；`ui_sidebar_test_threads_height` 一致 |
| L4 | 组件参数化；`tools/check-deps.sh` 加一条：`src/ui/views/` 里不许出现 `ui_layout_thread()` | composition“组件” | L3 | 截图一致；检查脚本在旧代码上报错、改完通过 |
| L5 | 几何树和解释器；A、C 改为树；容器状态收进按节点的表，会话存档加一版（旧版按名字映射） | composition“预设”“容器的状态” | L4 | 截图一致；用 L0 时的存档启动，标签、宽度、面板开合原样；**跑一次全量 `tests/run.sh`** |
| D1 | core：`EV_PROJECT_SUMMARY`（带等你和出错的会话列表）、`CMD_THREAD_SEEN`、`CMD_PROJECT_MOVE`；迁移两步（`seen_turn`；`sort_order` 和图标列） | dock“数据（core）” | 无 | 单元测试：线程状态变化后的计数、删除线程或项目、迁移；`tools/fuzz.sh replay` 通过；启动时摘要和项目一起到，不多一次往返 |
| D2 | `kit_project_tile`：静止样子、一次性动画、“上次见到的状态”表（第一次见到不播、1.5 s 去抖） | dock“状态和动画” | 无 | `tests/unit/test_dock.c` 的优先级和去抖；自测截图每种状态，深浅两套主题；动画关掉时没有任何唤醒 |
| D3 | CUI 的 Dock 按上表扩展；`kit_dock` 包装；放大函数抽成纯函数并有单元测试 | 本页“参考”、dock“放大” | 无 | CUI `ctest` 通过（已知失败见 `docs/testing.md`），组件截图更新；ycode 的单元测试覆盖放大函数的四条性质；60 个图块打开并放大时 Dock 一帧 ≤ 0.3 ms |
| B1 | 工作台：预设数据和策略、`PREF_LAYOUT` 第三个值、项目头无项目列表、编辑区 `panel_auto`、`split` 的 `float_below` | bench 全文 | L5 | 自测 `LAYOUTBENCH`（bench“测试”）；三种窗口尺寸截图看过；A、C 的自测照旧通过 |
| D4 | rail：接进 A（`dock_slot`，可选）和工作台；选中竖条、悬停卡片（含等你和出错的会话）、右键、拖动排序、滚动和虚拟化 | dock“rail” | L5、D1、D2 | 自测 `DOCK` 的 rail 部分：60 个项目、`900x700` 和 `1100x600`；拖动后顺序在 core 里；C 里没有 rail |
| D5 | 底部 Dock：把手、开合判断、`kit_dock` 接进状态栏；`PREF_DOCK_IDE`、`PREF_DOCK_BENCH`；快捷键 ⌘⌥1–9、⌘⌥0、⌘⌥↓ | dock“底部 Dock”“键盘” | D3、D4 | 自测 `DOCK` 全部：逐帧确认打开和放大真的在动、不越出窗口；启动后 30 帧没有一次性动画；mock agent 进入审批时恰好弹跳一次、把手扩散一次；快捷键在设置里能改、和现有的不冲突 |
| D6 | 项目图片：`RK_PROJECT_ICON`、固定候选路径、右键更换和恢复首字母、UI 纹理缓存和指标 | dock“头像和项目图片” | D1 | 自测：仓库里放一张 `assets/logo.png` 显示出来、换图后更新、恢复首字母后不再找；超过 2 MB 的跳过；纹理字节数在指标里；`tools/fuzz.sh replay` 通过；**跑一次全量 `tests/run.sh`**，批结束 |

```
L0 ──► L1 ──► L2 ──► L3 ──► L4 ──► L5 ──► B1
                                    └──► D4 ──► D5
D1 + D2 ─────────────────────────────────► D4
D3 ──────────────────────────────────────────────► D5
D1 ──► D6
```

- L 线是硬顺序：每一步都靠上一步的“截图一致”兜底。
- D1、D2、D3 和 L 线互不依赖，可以在 L 的间隙做。
- D4 要等 L5：rail 是几何树里的 `dock_slot` 节点，不在旧框架里先接一次再改。
- 第 2、5 步改到 `chrome.c` 这类共用代码；L5 和 D6 各跑一次全量。

## 每一步的流程

同第 12、13 批：先对着代码核设计，不一致的先改设计；新断言先在旧代码上失败一次；L 线的每一步单独提交，提交信息写“截图一致”。做完把实现说明写进 `docs/ui.md`（新开“布局：组件、容器、预设”“工作台”“项目 Dock”三节），设计里的条目标“已做”。

## 落地时要改的

- `docs/structure.md`：UI 层加 `src/ui/layout/`。
- `src/ui/ui_internal.h` 的文件表、`CMakeLists.txt` 的 UI 列表：`layout/` 的文件和 `views/dock.c`。
- CLAUDE.md 的“界面规则”加一条（L5 之后）：布局的差别写进预设（几何树和 `ui_layout` 策略），组件里不判断布局；开合、最大化、窄窗口用 `ui/layout/` 的容器，不自己写。
- `docs/cui.md`：`cui_dock` 的新选项；`third_party/cui/README.ycode.md` 同步。
- `docs/testing.md`：`tools/shot-diff.sh`、`LAYOUTBENCH`、`DOCK` 的环境变量和数字。

## 不在这一批

- 用户自己编辑布局、拖拽式布局编辑器。
- C 布局里的 Dock 和“下一个等你的会话”快捷键。
- 工作台会话列表的“所有项目”开关（用户定不要）。
- 多窗口；Dock 里显示 bot 的文件夹。
- SVG、ICO 格式的项目图标。
