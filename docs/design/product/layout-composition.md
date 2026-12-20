# 布局 = 组件 + 容器 + 预设

[设计总览](../README.md) · 相关：[`layout-bench.md`](layout-bench.md)（工作台布局，第一个按这里做的新预设）、[`project-dock.md`](project-dock.md)

**已做（2026-12-09，第 14 批）**：实现说明在 `docs/ui.md` 的“布局：组件、容器、预设”“工作台布局”“项目 Dock”三节；和这里不同的地方逐条记在 `docs/plans/14-layout-dock.md` 的状态里。

**决定（2026-12-09，用户）**：

- 界面分三层：**组件**（只管自己的内容）、**容器**（分栏、区块栈、标签宿主、浮层，动画和拖动只写一次）、**预设**（A、C、工作台 = 一棵几何树 + 一组行为策略）。
- 几何树用**静态数据加一个解释器**，不是每个预设各写一个函数。树是内部数据，**不开放给用户编辑**。
- **先重构、再做工作台**：下文第 1–5 步做完时 A 和 C 的行为、样子都不变。
- 重构的回归门槛：A、C 在固定窗口尺寸下的自测截图，**重构前后逐像素一致**（只用来查重构，不是和别的产品做像素比对）。
- C 保留，仍是默认布局。

## 为什么

现在（2026-12-09，`master` `e3e32b3`）的问题有三处：

1. **分栏逻辑写了五份。** fold、拖动、最大化、挤压淡出、窄窗口盖住，分别在 `chrome.c` 的 `ui_window`（侧栏）和 `term_split`（终端）、`threadpage.c`（对话页和面板）和 `drawer_split`（抽屉）、`botpage.c`（对话和 bot 面板）、`sidebar.c` 的 `GRIP`（会话区高度）里各写一遍。`docs/ui.md`“动画”一节里那些坑（按完整尺寸排版再露出；被挤走的一侧给像素尺寸，不能用 FILL；最大化不用弹簧）是一处一处分别修的。
2. **布局判断散在组件里。** 9 个文件、35 处 `ui_layout_thread()`，既有几何（画不画顶栏、标题放哪）也有行为（会话是标签还是页、⌘0 做什么、会话列表列哪些项目）。加一种布局就要把它们都改成三路分支。
3. **区块头部重复。** “Bots”“会话”的标题行加按钮，在 `ui_threadpage_sidebar` 和 `sidebar.c` 的 `bots_panel`、`threads_panel` 里各写一份。

分层以后，新布局 = 一份树 + 一份策略；容器的动画和窄窗口规则修一次，所有布局一起好。

## 组件

只画自己的内容，不知道自己在哪种布局里。统一入口：

```c
typedef struct {
    int64_t root;           /* 它属于的 root（文件、视图、终端），0 无 */
    ui_thread *thread;      /* 它属于的会话（对话、变更），NULL 无 */
    float w, h;             /* 容器给的尺寸（上一帧量出的，第一帧按窗口估） */
    const ui_comp_opts *o;  /* 下表“参数”一列，由几何树的叶子给 */
} ui_comp_ctx;
typedef void (*ui_comp_fn)(cui_ctx *ui, const ui_comp_ctx *c);
```

| 组件 | 现在的代码 | 变成参数的布局判断 |
|---|---|---|
| 项目头 | `sidebar.c` 的 `context_bar`、`project_button` | `project_list`：菜单里列不列项目（工作台里切项目归 Dock） |
| Bots 列表 | `ui_bots_list` | 行数上限 |
| 会话列表 | `ui_thread_list` | `scope_all`：所有项目（C）/ 当前项目（A、工作台）；等你的置顶照旧 |
| 视图宿主 | `ui_files_tree`、`ui_search_view`、`ui_git_view`、`ui_view_switch` | 视图切换放在自己顶上还是交给外面的标题行 |
| 对话 | `ui_conversation_of` | `title_in_bar`：标题放进标题栏那一条（C、工作台）还是自己顶上 |
| 编辑区 | `tabs.c`、`panes.c` | `thread_tabs`：收不收会话和草稿的标签（只有 A 收） |
| 终端 | `ui_term_panel` | — |
| 启动页 | `threadpage.c` 的 `launcher` | — |
| 状态栏 | `chrome.c` 的 `status_bar` | `dock_handle`：中间留不留 Dock 把手 |
| Dock | `dock.c`（新） | rail / 底部 |
| bot 面板 | `botpage.c` 的 `panel` | — |

组件里不再出现 `ui_layout_thread()`；它们要的差别都从 `o` 或者行为策略（下文）来。

已做（L4，2026-12-09）：L1 之后组件的差别都已经从 `ui_lay()` 的字段来（会话列表的范围、对话标题的位置、编辑区收不收会话标签……），这些是行为，不另做成参数。`o` 只留给“同一个组件在同一个布局里出现两种样子”的情况，到用到时再加（工作台的项目头不带项目列表，B1；状态栏的 Dock 把手，D5）。`tools/check-deps.sh` 检查：除了布局自己的代码（`src/ui/layout/`）、选布局的地方（设置、命令面板的切换布局命令）和自测，谁都不许问“是哪个布局”（`ui_layout_thread`、`LAYOUT_IDE`、`LAYOUT_THREAD`、`PREF_LAYOUT`、`ui_lay()->id`）。

## 容器

放在新的 `src/ui/layout/`（一个领域一个子目录）：`layout.h`（类型）、`split.c`、`stack.c`、`tabs_host.c`、`overlay.c`、`tree.c`（解释器）、`presets.c`（三个预设的数据和策略）。按规则更新 `ui_internal.h` 的文件表和 `CMakeLists.txt`。

### split：分栏

| 参数 | 说明 |
|---|---|
| `axis` | 左右 / 上下 |
| `fold_side` | 哪一侧能收起（无 / 前 / 后），`kit_fold_progress` 160 ms，按完整尺寸排版、边长边露出 |
| `max_side` | 哪一侧能最大化，`kit_ease_progress` 220 ms；被挤走的一侧按**像素尺寸**排版、裁剪、`kit_squeeze_opacity` 淡出，到头才不构建 |
| `min_a`、`min_b`、`def` | 两侧最小尺寸、可调那一侧的默认尺寸 |
| `drag` | 分隔线能不能拖；1 px 线、两侧各 3 px 可拖，悬停和拖动时高亮 |
| `cover_below` | 容器窄于这个值时，打开的那一侧**盖住**另一侧而不是挤（合并 `PAGE_NARROW`、`BOT_NARROW`） |
| `float_below` | 窄于这个值时，可收起的那一侧改为**浮在另一侧上面**（工作台的左栏），点另一侧自动收起 |

换掉的五处：`ui_window` 的侧栏、终端的上下分栏和最大化、`threadpage.c` 的页和面板、`drawer_split`、`botpage.c`。

### stack：区块栈

竖排的区块。每块：标题行（文字、按钮，按钮悬停才出的照旧）、能否折叠（`kit_fold_*`）、高度规则（**按内容** / **填满剩余** / **可拖**，三选一）、空间不够时的让位优先级（先压优先级低的，压到最小高度后它自己滚动）。A、C、工作台的侧栏都是它；`GRIP` 换成“可拖”。

### tabs_host：标签宿主

一条标签加下面的内容。C 面板的标签条、A 主区的顶栏都换成它；标签切换照旧滑动（`kit_segmented` 的做法），内容淡入。

### overlay：浮层

底部 Dock、窄窗口里浮起的左栏、快速打开（`picker.c` 已经是卡片，只把定位交给它）。最大尺寸受窗口限制（“可视区域与尺寸”一节）。

### 容器的状态

每个容器节点的状态（尺寸、开合、最大化）按**（预设，节点 id）**存，节点声明自己归**窗口**还是归 **root**：

- 归窗口：侧栏宽度、区块的高度和折叠、终端高度。
- 归 root：面板开没开、显示哪个标签、最大化（`session.c` 已经按 root 存这些，换成按节点存）。

~~`M.sidebar_width`、`M.page_width`、`M.term_height`、`M.panel_open`、`M.panel_max`、`M.bots_panel_closed` 这类字段收进这张表；存档格式加一版，读旧版时按名字映射过来。~~

**改定（L5，2026-12-09）：不搬。** 量过：这些字段在 `src/ui` 里约 250 处，绝大多数是开合标志（`sidebar_shown` 76、`panel_open` 43、`term_open` 27、`panel_term` 24……），它们是动作和快捷键读写的行为状态，不只是容器的；只有五个尺寸（侧栏宽、页宽、终端高、抽屉宽、会话区高，共 34 处）纯属容器，而存档已经按名字存它们。搬过去要改两百多处、存档升版，换来的只是字段换个地方。所以现有的状态留在 `M`、存档不变；以后新节点（工作台的）要自己的尺寸时，加一张按节点 id 的小表（存档里一个 `sizes` 对象，不升版本），A、C 想共用时用同一个 id。

### 自测探针

容器按节点 id 统一提供：这一帧画了没有、是否在途中、途中移动的跨度（现在的 `max_moved`、`squeezed_frames`、`sq_lo/sq_hi`、`drew[]`）。各文件里那些 `static` 探针随替换删掉，自测改成按节点 id 查。

## 预设

### 几何树

已做（L5，2026-12-09）：`src/ui/layout/tree.h`、`tree.c`、`presets.c`。和下面的草稿不同处：节点的“每帧会变的东西”由节点自己的函数填（`split`、`section`、`box`），所以树本身是 `static const`；多一种 `LN_SEQ`（几个孩子依次排、不加盒子）和 `LN_GAP`；`chrome.c` 的 `ui_window` 只剩标题栏、`ui_layout_build(ui_lay()->tree)`、状态栏。

```c
typedef enum { LN_ROW, LN_SPLIT, LN_STACK, LN_TABS, LN_LEAF, LN_DOCK_SLOT } ui_lnode_kind;
typedef struct ui_lnode {
    const char *id;                 /* 稳定的名字：状态和自测按它找；也是 cui_push_id */
    ui_lnode_kind kind;
    kit_split_opts split;            /* LN_SPLIT */
    ui_section_opts section;        /* 作为 stack 的一块时 */
    ui_comp_fn comp;                /* LN_LEAF */
    ui_comp_opts opts;              /* LN_LEAF 的参数 */
    const struct ui_lnode *kids[6]; /* 子节点，NULL 结束 */
    bool per_root;                  /* 状态归 root */
} ui_lnode;
```

`static const`，编译期确定，不分配。解释器 `ui_layout_build(ui, preset)` 每帧从根走一遍，调容器和组件；控制在几百行，只认这几种节点。特殊情况给容器加参数，不在树里写分支。

```
A        row ─ dock_slot(rail，可选)
             ─ split→ 前(可收起): stack[项目头, 视图宿主(填满), Bots(折叠), 会话·本项目(可拖)]
                      后: split↓ 前: 编辑区(收会话标签)  后(可收起、可最大化): 终端
         状态栏(把手，可选)

C        split→ 前(可收起): stack[Bots, 会话·全部(填满)]
                后: split→ 前: 对话(标题在标题栏)
                           后(可收起、可最大化、窄时盖住): tabs[编辑区 | 终端 | 启动页]
                                                       + split→(抽屉: 视图宿主 | 内容)
         状态栏

工作台   见 layout-bench.md
```

### 行为策略

几何树只管摆放；“东西打开在哪、点了做什么”放在每个预设的策略里：

已做（L1，2026-12-09）：`src/ui/layout/layout.h`、`presets.c`。以后的预设用到的字段在加它们的那一步加（`panel_auto`、`launcher`、`dock` 等在 B1、D5）：

```c
typedef struct ui_layout {
    int id;                       /* LAYOUT_* */
    bool thread_page;             /* 会话是页（C、工作台），否则是标签（A）；面板的标签只有文件和 diff */
    bool scope_all;               /* 会话列表列所有项目（C）；否则当前项目（A、工作台） */
    bool views_in_panel;          /* ⌘1–3 和视图切换开面板的抽屉（C）；否则侧栏的视图（A、工作台） */
    bool threads_key_sidebar;     /* ⌘0 开关左栏（C、工作台）；否则切到会话（A） */
    bool own_bars;                /* 页和面板有自己的栏，在标题栏那一条；侧栏没有顶栏（C、工作台） */
    bool term_in_panel;           /* 终端是面板的一个标签，除非 PREF_TERM_PLACE 放底部（C、工作台） */
    void (*sidebar)(struct cui_ctx *ui);   /* L5 的树之前：侧栏卡片和主卡片里放什么 */
    void (*main)(struct cui_ctx *ui);
} ui_layout;
const ui_layout *ui_lay(void);    /* PREF_LAYOUT 选的那个 */
```

35 处 `ui_layout_thread()` 改成按特征判断（`ui_lay()->thread_page`），`ui_layout_thread()` 已删掉。C 的 `follow()`（打开文件时面板跟着打开）是行为，按 `thread_page`、`views_in_panel` 和以后的 `panel_auto` 走。

**更正（L1 时核对代码）**：A 的会话列表本来就只列当前项目（`threadlist.c` 的 `listed`），只有 C 列所有项目。所以工作台“只列当前项目”不是新东西，`scope_all = false` 就是。

## 不做什么

- 不开放给用户编辑布局，也不做拖拽式布局编辑器。以后要做时数据结构已经在了，但那是另一份设计。
- 不把行为放进几何树。
- 解释器不支持条件和循环；一个预设要两种形状（比如工作台的 rail 和底部 Dock）用节点的参数表达（`dock_slot` 读设置），不写两棵树。

## 迁移步骤

每一步 A 和 C 的行为和样子都不变；每一步单独提交。

| 步 | 做什么 | 怎么验证 |
|---|---|---|
| 0 | 先截基线：A、C 在 `1400x900`、`1100x600`、`900x700` 下的自测截图（`LAYOUTC`、`TERMTABS`、`OPENFRAMES`、`SETTINGS` 等现有场景，冻结时间），存到 `tmp/layout-base/` | — |
| 1 | `ui_layout` 策略结构，替换 35 处 `ui_layout_thread()` | 只改写法；相关自测和截图逐像素一致 |
| 2 | `split`：先从 `threadpage.c` 抽出，再换 `botpage.c`、`ui_window` 的侧栏和终端、`drawer_split` | 每换一处跑对应自测，`max_moved`、挤压跨度等数字和之前一致；截图一致 |
| 3 | `stack`：换 A、C 的侧栏，区块头部合成一个 | 截图一致；`ui_sidebar_test_threads_height` 一致 |
| 4 | 组件参数化（上面“组件”表），组件里不再有 `ui_layout_thread()`；`tools/check-deps.sh` 加一条：`src/ui/views/` 里禁止出现它 | 截图一致 |
| 5 | 几何树和解释器；A、C 改为树（容器状态的表见上文“改定”：不搬） | 截图一致；全量 `tests/run.sh` |
| 6 | 工作台：一份树 + 一份策略 + 窄窗口浮起 | `layout-bench.md` 的测试 |
| 7 | Dock 接入 A（可选）和工作台（必需） | `project-dock.md` 的测试 |

逐像素一致的比较：同一构建目录、同一字体，冻结时间（`kit_motion_freeze`）后截图，按文件逐字节比；有差别时出差分图放 `tmp/`。第 2、5 步改到共用的框架代码，按 CLAUDE.md 跑全量 `tests/run.sh`；性能上跑 `tests/bench.sh` 的帧耗时项，解释器的开销要在噪声以内。

## 和其他规则的关系

| 规则 | 这里 |
|---|---|
| 开合和切换一律有动画 | 由容器统一保证，组件不再自己做开合 |
| 浮层和容器不超出窗口 | `split` 的最小尺寸、`cover_below`、`float_below`；`overlay` 受窗口限制 |
| 视图只用 kit | 容器在 `ui/layout/`，用 CUI 的布局原语和 kit；组件规则不变 |
| 同一帧的部件 id 不重复 | 解释器按节点 id `cui_push_id` |
| 窗口布局归客户端（R5） | 容器状态都在 UI，按窗口或按 root 存进会话存档 |
