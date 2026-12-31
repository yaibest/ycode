# 手机端：iOS 和 Android 的客户端

2026-12-17 定 · 计划见[第 17 批](../../plans/17-mobile.md) · 依赖[远程](../remote/remote.md)（第 9 批，主线已做完）

## 已定（2026-12-17，用户定）

| 决定 | 内容 |
|---|---|
| 只做客户端 | 手机上不跑 core、不跑 agent；它是远程模式里的一台“设备”，连电脑（或服务器）上的 core |
| 两个原生应用 | iOS 用 Swift 和 SwiftUI，Android 用 Kotlin 和 Jetpack Compose；不用 CUI，不用跨平台 UI 框架 |
| 放在本仓库 | `apps/ios/`、`apps/android/`；协议、C 客户端库和两个应用在同一个提交里一起改 |
| 最低系统 | iOS 17，Android 8（API 26） |
| 权限 | 手机配对时默认给 FULL 档：发消息、答审批、新建会话、添加项目都能做；只给本机的命令（`LOCAL`）照旧不行 |
| 范围 | 核心是**会话**和**项目**；查看文件、终端、编辑是锦上添花，排在后面 |
| 依赖 | 优先用成熟的库，不自己造；许可证规则同桌面（能并进 Apache-2.0） |

**再定的（2026-12-18，用户定）**：

| 决定 | 内容 |
|---|---|
| Git | 手机上**只看**改动和 diff，不暂存、不提交、不推送、不建 PR：收尾回电脑上做 |
| 编辑 | 做**简单版**：系统文本框改小文件并保存，着色用 `src/syntax`，走 core 的外部改动检测；不引编辑器库 |
| 推送 | **先不做**。以后做时是一个**单独的通知服务**，不和中转平台（ycode-platform）放在一起：中转平台用户可以自己部署，而推送服务的地址和 APNs / FCM 的凭据必须在打包上架时写进应用，换不了，所以两者分开 |
| 发布 | 先走 **TestFlight 自用**（隐私清单、发布版验证、出口合规）；公开上架以后再说 |
| bot | 手机上**不做**（2026-12-18 用户：bot 本身还没用明白） |

这一条取消了此前“移动端不做”的决定（[`design/README.md`](../README.md)、[`plans/README.md`](../../plans/README.md)、[`product/feature-gaps.md`](../product/feature-gaps.md)）。

## 分层

```
apps/ios（Swift，SwiftUI）           apps/android（Kotlin，Compose）
  界面、导航、系统接口                   界面、导航、系统接口
        │  Swift 直接 import C 头文件          │  JNI（一个薄的 .c 桥）
        └────────────────┬─────────────────────┘
                  include/ycode_client.h
             src/client/（纯 C，C99）
   连接（libnpf）· 帧和编解码 · 资源订阅和版本 · 客户端的读模型
   · 配对和环境目录 · 显示缓存 · 文案的参数
        │ base、proto、text、syntax、os；libnpf、libuv、zstd、yyjson
        ▼
   电脑上的 core（不变）
```

**原则：手机上的 Swift 和 Kotlin 只写界面和系统接口。** 连接、协议、解析外部输入、版本和缓存的规则都在 `src/client/` 的 C 里，只有一份，桌面窗口以后也用它。理由：

- libnpf（Noise IK、AnLiu、UDP 和 WS 中转、打洞）是 C，不可能在两种语言里各写一遍。
- `yc_msg` 的载荷是按种类约定的格式（制表符分隔的行、JSON、`s1`–`s4` 各有含义，见 `proto/msg.h`）。让 Swift 和 Kotlin 各自解析，三份解析迟早不一致，也没有 fuzz 兜底。
- 解析外部输入的代码要有 fuzz target，这套设施在 C 这边。

### `src/client/`：新的一层

| 层 | 目录 | 可以依赖 |
|---|---|---|
| 客户端核心 | `src/client/` | base、proto、text、syntax、os；libnpf、libuv、zstd、yyjson。**不碰 core、ui、CUI** |

- `src/ui/` 以后也可以依赖 client（层表里 ui 那一行加上 client）。
- 从现有代码里移过来的（第 17 批第 1 步核对）：
  - `ui/link_npf.c`：只依赖 base、os、proto、libnpf、libuv，整个移过来。
  - `proto/link.c` 里“当前环境是远程”的那一半。
  - `ui/env.c` 里环境目录、切换和身份检查的部分。
  - `ui/res.c` 的订阅、版本和过期处理：只依赖 `tr.h` 里的一点东西，改成发文案 id。
- `ui/model.c` 依赖 `ui_internal.h` 和终端，不能整个搬。客户端的读模型（项目、会话摘要、条目窗口）在 client 里重写，按桌面现有的语义来，桌面以后逐步改用它。
- **没有本机 core 的模式**：手机上只有远程 link，没有“家”。现在由本机 core 存的东西（环境目录 `remote/environments.json`、每个环境的窗口状态、`machine.id`、配对后钉住的主机公钥、`local.json`）改由 client 存，放在应用沙盒里的数据目录。桌面照旧由本机 core 存，两种模式由 `ycc_open` 的参数区分。

### `ycode_client.h`：对原生暴露的接口

接口要小、稳定、不带指针所有权的陷阱。草案（第 1 步定稿）：

```c
typedef struct ycc ycc;
typedef void (*ycc_wake_fn)(void *user);          /* 从 client 的线程调，原生切回主线程后再 ycc_drain */

ycc *ycc_open(const char *data_dir, const char *secret_dir, ycc_wake_fn wake, void *user);
void ycc_close(ycc *c);                            /* 有截止时间：取消、关连接、最多 2 s */

/* 环境：配对、列表、连接、删除 */
int  ycc_pair(ycc *c, const char *link, int64_t req);    /* ycode://pair/...、分享码 */
int  ycc_connect(ycc *c, const char *env_id);

/* 订阅：视图出现时 use，消失时 drop；同一个键多次 use 只算一份 */
void ycc_use(ycc *c, const char *view_key, int prio);
void ycc_drop(ycc *c, const char *view_key);

/* 修改类命令：JSON 进，结果按 req 回 */
void ycc_cmd(ycc *c, const char *json, size_t len, int64_t req);

/* 主线程上取出变化：哪些视图有新版本，各自的快照 */
int  ycc_drain(ycc *c, ycc_change *out, int cap);
ycc_blob ycc_view(ycc *c, const char *view_key);  /* 一块 JSON，交给调用方，用完 ycc_blob_free */
```

- **视图快照是 client 拼好的 JSON**，键按屏幕来，不按 `RK_*`：`envs`、`projects`、`threads:<项目>`、`thread:<id>:<窗口>`、`ask:<id>`、`dir:<root>:<path>`、`file:<root>:<path>`。各种 `RK_*` 和 `EV_*` 的格式只在 client 里解析一次。JSON 的形状写进 `docs/mobile.md`，带版本号，加字段向后兼容，删改字段要升版本。
- **线程**：client 有自己的线程跑 libuv 的 loop，原生从不在那个线程上做事。队列从空变成非空时调一次 `wake`，原生在主线程 `ycc_drain`（iOS 用 `DispatchQueue.main.async`，Android 用 `Handler.post`）。和桌面一样，流式文本每轮 loop 合并成一次变化。
- **命令用 JSON**：`{"cmd":"prompt","thread":12,"text":"…","files":[…]}` 由 client 翻成 `CMD_*`，原生不认识 `CMD_*` 的编号。所有修改类命令都带请求号（R3/R4/R8），结果按请求号回。
- **文案**：core 发来的 `core-…` id 和参数原样交给原生，由原生用生成的字符串表翻；外部程序的原话照原样传。
- **错误**：暂时性的（断线、超时）在快照里标“过期”并保留旧数据；永久性的（协议对不上、被撤销）给出原因的文案 id。界面不会一直停在“连接中”。

### 版本错位

手机应用经应用商店更新，和主机的 YCode 不会同步，两边差几个版本是常态。

- 握手照现有的 `[YC_PROTO_MIN, YC_PROTO_VERSION]` 范围和能力位（`CMD_HELLO` 的 i3、ver）。
- `CMD_*` 和 `EV_*` 新的种类只往后加（`proto/msg.h` 已有这条规则）。客户端遇到不认识的事件和资源格式里多出来的字段一律忽略。
- 对不上时给明确的提示：“主机的 YCode 需要更新”或“请更新手机上的 YCode”，不出空白页。
- `docs/mobile.md` 维护一张表：手机应用的每个版本最低要求的主机构建。

## 评估（2026-12-17，第 1 步之前对着代码核的）

### 现有代码能直接用多少

| 部分 | 现状 | 结论 |
|---|---|---|
| `ui/link_npf.c`（632 行） | 只依赖 base、os、proto、libnpf、libuv，自己有线程和 loop，UI 线程从不碰 libnpf；对外是 `yc_link_impl` 的一张函数表加 `yc_link_npf_target` / `_platform` | **整个移进 client**，几乎不改 |
| `proto/link.c`（83 行） | “家”（本机 core）常在、远程 link 至多一条，事件按来处合流 | 手机上没有家：`yc_link_remote_*` 那一半要能在“没有家”时单独用。改动小，但桌面每个命令都经过这里，要跑全量 |
| `ui/res.c`（462 行） | 不依赖 CUI，只用了 `tr.h` 的两个文案；按“帧”数使用（`frame_begin` / `frame_end`、宽限 2 s），单线程 | **移进 client**：帧改成 client 线程上的定时节拍，“这一帧用了”改成原生显式的 use / drop 加引用计数；缓存、版本、RES_SAME、重连的逻辑原样留着 |
| `ui/env.c`（573 行） | 环境目录、平台配置、显示缓存、每个环境的窗口状态、备份副本、身份钉住，**全部经 `CMD_ENV` 存在本机 core 里**（`core/remote/envs.c`，440 行）；还和读模型 `M`、设置、ssh 绑在一起 | **不能搬**。手机上 client 自己存这几样（见下面的“没有家”）；文件格式从 `core/remote/envs.c` 抽成 proto 里的纯函数，两边共用 |
| `ui/model.c`（2055 行，处理 50 种事件） | 主要是数据，但夹着界面的副作用：CUI 的着色区间类型、`TR` 的提示文字、终端回收、编辑器回调、会话恢复、偏好 | **不能整个搬，第 1 步也不拆它**。client 新写 P0 要的读模型（项目、会话摘要、条目窗口、审批）；事件载荷的解析（`EV_SUMMARY` 的各行、项目摘要）抽成 proto 里的纯函数，桌面的 `model.c` 改用同一套，这样两个读模型不会各解析一遍 |
| `proto/wire.c`、`chan.c`、`zc.c`、`items.c`、`hold.c`、`platform.c` | 纯函数，已有 fuzz | 直接用 |
| `tests/wireclient.c` | 不带窗口、用帧和 core 说话的测试客户端，已能走审批 | client 的无界面端到端测试照它写 |
| 权限档 | 设备经平台连上时主机的辅助进程给 FULL（`core/remote/host.c`），设备表能降成 VIEW（`core/remote/devices.c`） | **不用改**，“手机默认 FULL”已经是现状 |
| libnpf | 上游代码里有 iOS 和 Android 的分支（`platform/sys_posix.c`、`hostinfo.c`、`platform.c`） | 编得过的可能性大，但我们的补丁 0001–0005 和 CMake 没在这两个平台上试过：**先验证** |

### 改了设计的地方

- **手机上的“家”**：client 里放一个本机的小存储，代替本机 core 存的那几样：环境目录、平台配置、身份钉住（第一次见到的 machine id）、显示缓存。手机上不需要窗口状态的大部分和未保存备份（P0 没有编辑），这两样不做。
- **密钥放哪**（改前面“安全”一节的说法）：libnpf 把身份、钉住的主机公钥、`local.json` 写在它的 `data_dir` 里，是文件。改成 Keychain 或 Keystore 要给 libnpf 加补丁。先不改：`data_dir` 放在应用私有目录，iOS 上开文件保护（首次解锁后才可读、不进 iCloud 备份），Android 放应用私有存储（不进自动备份）。真要放进 Keychain 时再给 libnpf 加一个存储钩子的补丁。
- **视图快照按条目分，不按整个会话**：一个长会话整块拼成 JSON，每来一个 token 原生就要解一遍，违反“主线程上处理一次变化不超过 1 ms”。改成两级：`thread:<id>` 只是索引（条目的 seq 和版本，按窗口分页），`item:<id>:<seq>` 是一条条目的内容；流式时只有正在长的那一条变，`ycc_drain` 报的是“哪几条变了”。列表类（项目、会话）同样按行给版本。
- **client 的线程模型**：res 和读模型都在 client 线程上，快照也在那里拼好，原生拿到的是交出所有权的一块 JSON。原生主线程上只解码变化的那几块。

### 量（只用来排序）

| 部分 | 行数 |
|---|---|
| 移动：`link_npf.c`、`res.c`、`link.c` 的远程一半 | 约 1200 行搬过去，改约 300 行 |
| 抽到 proto 的纯函数：环境目录的格式、`EV_SUMMARY` 和项目摘要的解析，桌面跟着改用 | 约 600 |
| client 新写：没有家的存储、P0 的读模型、视图快照、命令 JSON、`ycode_client.h` | 约 2500–3000 |
| 测试：单元、fuzz、对着 mock 主机的端到端 | 约 900 |

合计约 4500 行（其中约 1200 行是搬的）。

### 风险和对策

| 风险 | 对策 |
|---|---|
| libnpf 和我们的补丁在 iOS、Android 上编不过或握手不通，这是整条路最大的未知 | **在动任何代码之前先做验证**（计划第 1 步）：只编 libuv、libnpf、proto，写一个几十行的 C 程序，在 iOS 模拟器和 Android 模拟器上经直连连本机的 `ycoded`，收到 `EV_HELLO` 就算通。不通就停下来重新评估 |
| 移 `link_npf.c`、`res.c`、改 `link.c` 让桌面回归 | 搬的那一步只搬不改行为，跑全量 `tests/run.sh` 和远程相关的自测（直连、平台、切换环境） |
| 两个读模型各自解析事件，迟早不一致 | 解析抽进 proto，两边共用，加 fuzz target |
| 主机和手机版本错位 | 按“版本错位”一节；第 1 步就把 client 的能力位和“主机太旧”的提示做进去 |
| iOS 切后台后 libnpf 的线程和 UDP 套接字被挂起 | 验证那一步一起看：切后台再回来，会话能不能自己恢复，要多久 |

## 界面（2026-12-17 定）

三套方案的原型在 `research/ycode-手机端界面方案.html`，用户定了：以 A（收件箱优先）为主，结合 B 的项目层级和 C 的快速切换；YCode 色调；冷启动回到离开的地方；终端进第一版。第二版原型（工作台四个标签）在 `research/ycode-手机端界面v2.html`，用户看过后改了两处（模型这些回到输入框里、改动 / 文件 / 终端不常驻），照改后的是第三版 `research/ycode-手机端界面v3.html`；生成脚本在 `research/mobile-ui/`。下面以第三版为准。

**结构**

```
标签栏 / 导航栏：  会话（收件箱） ｜ 项目 ｜ 设置
                       │             │
                       └──→ 对话页 ←───┘   只有对话和输入框
                            点标题 → 切换面板
                            右上角菜单 → 改动 · 文件 · 终端（各自一个页面）
```

- **会话**（首页）：当前环境里所有项目的会话，按“等你 → 运行中 → 最近”分组；顶部筛选（全部 / 等你 / 运行中）和搜索；左滑等你的行直接允许或拒绝，长按（iOS 上下文菜单、Android 多选）置顶、稍后、归档、重命名。
- **项目**：项目列表（各自的计数），点进去是这个项目的会话列表和“新会话”。
- **设置**：环境（切换、配对、重命名、删除）、通知、外观、语言、关于（许可证清单）。
- **冷启动和回到前台**：回到离开时的那一屏（系统的状态恢复）；离开超过 30 分钟则回到收件箱。

**对话页**：只放对话。顶部是会话标题（可点，打开切换面板）和“项目 · agent”（会话用了工作树时标出工作树的名字），右上角一个菜单按钮（iOS 的 ⋯，Android 的 ⋮）；会话有改动时按钮上带改动的文件数。

- **输入框**（和 Claude、Codex 的应用一样）：一个圆角的框，上面是文字，下面一排：＋（相册、相机、@ 文件）、agent · 模型（点开是一个菜单：agent、模型、思考层级，在输入框上方弹出；换 agent 会接着这个会话）、权限模式、发送（这一轮在跑时变成停止）。选项只列这个 agent 这次会话真的报告了的（ACP 的 configOptions）。
- **审批卡**固定在输入框上方：允许一次、总是允许、拒绝。
- **右上角菜单**：改动（N 个文件）、文件（文件夹名）、终端（几个在跑）；然后是同项目新会话、重命名、置顶、归档、停止。iOS 是导航栏按钮的 UIMenu，Android 是 M3 的下拉菜单。改动、文件、终端不常驻：它们不常用，多一层菜单不影响。

**菜单里的三个页面**（推进一个新页面，返回回到对话；都绑在这个会话的文件夹上，用了工作树时是那个工作树）：

| 页面 | 内容 | 和对话的联动 |
|---|---|---|
| 改动 | 这一轮改了的文件和工作区（相对 HEAD）的改动，点开是只读 diff（“整个会话”累计的要 core 加资源，见 `docs/mobile.md` 的“还没做”） | 对话里“编辑了 N 个文件”那一行点进来也到这里 |
| 文件 | 路径导航、文件树（git 状态字母）、搜索、只读预览（`src/syntax` 着色）、Markdown 预览、图片 | 长按文件“在对话里引用”：回到对话，插进输入框成为 `@文件` |
| 终端 | 这个文件夹的终端，几个之间用 chip 切换、可以新开；键盘上方一行特殊键（Esc、Tab、Ctrl、方向键、`|` `~` `/`）；可以横屏 | 对话里的命令可以“在终端里打开” |

**切换面板**（点标题）：iOS 是有半屏和全屏两档的 sheet，Android 是可拉高的底部 sheet。最上面是项目选择和“＋ 在 <项目> 新建”，然后是搜索，再是所有项目里“等你 / 运行中”的会话（不受项目选择影响），最后是所选项目的会话。“切项目”是换面板里列的会话和新建落在哪个项目，不是把当前会话挪走（会话只属于一个项目）。

**新会话 = 草稿状态的对话页**：没有表单。标题是“新会话 · <项目>”，点它就地换项目；输入框和对话页是同一个，多一个“工作树”开关；默认取进入时所在的项目和上次的选择（core 记着：`RK_AGENTOPTS` 的 `pick:`）；键盘直接弹出，打字、发送，发出第一条消息时 core 才建会话（和桌面的草稿一样）。入口：收件箱和项目页的新建（iOS 右上角撰写按钮，Android 的 FAB）、切换面板的“在 <项目> 新建”、对话页菜单的“同项目新会话”、桌面图标长按的快捷方式（iOS Quick Actions、Android App Shortcuts）。

**YCode 色调**：控件和交互照各自平台（导航、手势、sheet、菜单、Material 组件），只换视觉参数：官网的深色配色（默认深色，也有对应的浅色，跟随系统可选）；状态色运行蓝、等你琥珀、出错红、待查看绿；正文用系统字体，代码、工具行、小标签用等宽；圆角比系统收小。

## 功能和优先级

| 级 | 内容 | 用到的数据 |
|---|---|---|
| P0 | **配对和环境**：扫码或粘贴 `ycode://pair/...`、深链接打开、环境列表、切换、重命名、删除；连接方式和往返 | `EV_ENVS`、`EV_HELLO` |
| P0 | **项目**：列表（“等你”、运行中的计数来自摘要）、添加项目（浏览主机的文件夹）、项目图标 | 项目事件、`EV_SUMMARY`、`RK_BROWSE`、`RK_PROJECT_ICON` |
| P0 | **会话列表**：按项目分，置顶、归档、稍后；搜索 | `EV_SUMMARY`、`CMD_THREAD_MARK`、`RK_THREADSEARCH` |
| P0 | **对话**：条目分页（只在内存里留一个窗口）、流式回复、Markdown 和代码块高亮、工具行默认折叠（点开取全文）、子 agent 的行、停止、排队和插话 | `RK_ITEMS`、`RK_PAGE`、`EV_ITEM`、`RK_TOOLOUT` |
| P0 | **审批和提问**：卡片固定在输入框上方，允许一次、总是允许、拒绝；问题表单；到时和“YCode 代为同意”的状态 | `EV_SUMMARY` s3、审批的 CMD |
| P0 | **新会话**：草稿式的对话页；agent、模型、思考层级、权限模式在输入框里，工作树开关；第一条消息 | `RK_AGENTS`、`RK_AGENTOPTS`、`CMD_NEW_THREAD` |
| P0 | **发消息**：文字、从相册或相机附图片（上传走大块通道）、`@` 文件（取 `RK_FILEINDEX`，按需分批） | `CMD_PROMPT`、`CMD_ATTACH_IMAGE` |
| P0 | **改动**（对话页菜单里的页面）：这一轮和整个会话改了的文件、只读 diff | `RK_CHANGES`、`RK_DIFFFILE` |
| P0 | **文件**（对话页菜单里的页面）：文件树、搜索、只读预览（高亮用 `src/syntax`）、Markdown 预览、图片、在对话里引用 | `RK_DIR`、`RK_FILE`、`RK_FILEBODY`、`RK_IMAGE` |
| P0 | **终端**（对话页菜单里的页面，2026-12-17 用户定进第一版）：几个终端、看输出、输入；键盘上方的特殊键（Esc、Tab、Ctrl、方向键、`|` `~` `/`）；横屏 | 终端的 CMD 和 `EV_TERM_DATA`（按信用） |
| P0（12-17 加） | **子 agent 和后台任务**：输入框上方的活动条，一张 sheet 里看子 agent 的对话（只读）、后台任务的输出和停止 | `EV_SUMMARY` 的 blob、子线程、`RK_BGOUT`、`RK_BGCMD`、`CMD_BG_STOP` |
| P0（12-18 加） | **翻译**：回复翻译；发送前翻译的状态、重试和发原文；开关（电脑上的设置）。划词翻译用 iOS 系统自带的 | `RK_TRANSLATION`、`CMD_TRANSLATE`、`EV_SETTINGS` |
| A | **提问卡片**、断线时输入框的状态、按会话保存没发出的字、密钥进 Keychain、已归档 / 稍后的列表、“/”命令、“@”文件、子 agent 等审批时在活动 sheet 里提示 | 见计划第 17 批的 A |
| B | 加大显示缓存（存多少按量出的数定） | `client/viewcache.c` |
| D | **简单编辑**（见上面“再定的”）、添加项目、回退到某一轮、跨项目搜索会话、图片和 1 MB 以上的文件预览、工作树管理、换 agent 时连带选模型；可选：用量和额度（只看） | 文件的 CMD、`RK_BROWSE`、`CMD_REVERT`、`RK_THREADSEARCH`、`RK_IMAGE`、工作树的 CMD、`CMD_SET_AGENT` 的模型 |
| 已做（12-31） | **远程桌面和文件**：看、操作这台电脑的桌面，翻它的文件夹、互传文件；从首页的电脑卡片和设置里这台电脑的页面进。画面和文件页是 yremote-kit 的组件，自己的 libnpf 节点（`docs/mobile.md` 的“远程桌面和文件”） | `CMD_DESK_OPEN`、`RK_DESK` |
| F | iPad 两栏和横屏的专门布局；VoiceOver 走一遍 | — |
| 之后 | 推送“有会话在等你”（单独的通知服务，见“后台和推送”）；iOS 的 Live Activity；小组件 | 见“后台和推送” |

不做：推送（以后单独的通知服务）、bot、Git 的操作（只看改动和 diff）、角色、设置的大部分（手机上只有环境、翻译、外观、语言、关于）、Dock、运行配置。

## 第三方库

规则：

- 许可证必须能并进 Apache-2.0：MIT、BSD、zlib、Apache-2.0、公有领域可以，GPL、LGPL、AGPL、MPL 不行。**接入前打开它仓库里的 LICENSE 文件核实**，不凭目录网站。
- 用包管理器并钉死版本：iOS 用 Swift Package Manager 加提交进仓库的 `Package.resolved`；Android 用 Gradle 的版本目录加 `verification-metadata.xml`（校验和）。
- 用 `tools/gen-third-party-licenses.py` 给两个应用各生成一份许可证清单，随应用打包，界面里的“关于”能看。
- 能用系统自带的就不引库。

选定（2026-12-17 核实：许可证都打开了仓库里的 LICENSE 文件，日期和活跃度是当天 GitHub 上的）：

| 用途 | iOS | Android |
|---|---|---|
| 界面 | SwiftUI（系统） | Jetpack Compose（Apache-2.0） |
| 对话里的流式 Markdown | **MarkdownView**（LiYanan2004/MarkdownView，MIT，iOS 16+，3.0.0 2026-07）：`StreamingMarkdownReader` 按到达的片段增量解析，支持连续选中文字。备选 **SwiftStreamingMarkdown**（microsoft，MIT，iOS 16+）：专为 LLM 流式做的，新到的文字有动画，但只支持 GFM 的一个子集 | **multiplatform-markdown-renderer**（mikepenz，Apache-2.0，0.46.0 2026-10）：`rememberStreamingMarkdownState()` 追加片段，只重新解析末尾不稳定的部分；完整的 GFM |
| 对话里的代码块 | 我们的 `src/syntax`（见下面的“高亮”）：换掉 Markdown 库默认的代码块渲染，接入时核对它的自定义接口 | 同左；不用 `-code` 模块 |
| 消息列表和输入框 | 自己写：`ScrollView` 加 `LazyVStack`。现成的聊天库（ExyteChat、MessageKit）是即时通讯的样子，不适合 agent 的对话；也没找到许可证合规、还在维护的“LLM 聊天界面”库 | 自己写：`LazyColumn` |
| 查看代码（P1） | 不引库：`LazyVStack` 一行一行画，着色区间来自 `src/syntax` | 不引库：`LazyColumn` 一行一行画，同左 |
| 编辑代码（P2） | 候选 **Runestone**（simonbs，MIT，iOS 14+，UIKit）；它的着色和 Tree-sitter 绑在一起，要核实能不能换成我们的区间，不能就用系统 `UITextView` 加我们的区间 | 候选 **KodeEditor**（markusressel，MIT，原生 Compose，只画可见的行）；核实能不能接外部的着色，不能就用 Compose 的文本框加我们的区间 |
| 扫二维码 | AVFoundation（系统） | CameraX 加 ZXing（zxing-android-embedded，许可证待核实） |
| 密钥 | Keychain（系统，只在这台设备、首次解锁后可读） | Android Keystore（系统）包一层加密文件 |
| 终端（P2） | **SwiftTerm**（MIT；LICENSE 里还有 xterm.js 作者等人的版权，许可证清单里一起列） | **termlib**（connectbot/termlib，Apache-2.0，LICENSE 和每个文件的头都写着；内含 libvterm，MIT）：原生 Compose（`Terminal(terminalEmulator=…)`），只负责显示，字节由调用方喂（`writeInput`），按键从 `onKeyboardInput` 回来，正好对上我们的远程终端；输入法、软键盘的显隐、修饰键、选中、缩放、宽字符都做了；ConnectBot 和 Haven 在用。Maven Central 的 `org.connectbot:termlib`（2026-12 是 0.4.0，minSdk 24），还没到 1.0，接口在变，钉死版本 |

看过、不用的：

| 库 | 原因 |
|---|---|
| CodeEditorView（mchakravarty，Apache-2.0，iOS 17+，原生 SwiftUI） | 许可证和接口都合适，但 README 自己说是 pre-release 的质量，自带的词法规则只有 Swift、Python、Haskell、SQL 等几种。等它到 1.0 再看，可以替换 Runestone |
| STTextView | GPL-3.0 或买商业许可证 |
| CodeEditSourceEditor | 只支持 macOS |
| sora-editor | LGPL-2.1 |
| Stream Chat（iOS、Android） | 专有的源码许可协议 |
| Textual（MarkdownUI 的后继） | 要 iOS 18；也还没有流式接口 |
| MarkdownUI | 已进维护模式，每次整段重新渲染 |
| Markwon | 2021 年后没有发版，没有流式接口 |
| compose-richtext | README 自己说很实验性、路线不明 |
| compose-code-editor、CodeView（AmrDeveloper） | 一两年没有更新 |
| Termux 的 terminal-emulator、terminal-view | 许可证说不清：根目录 `LICENSE.md` 说仓库是 GPLv3，例外只说来自 Android-Terminal-Emulator 的代码保留 Apache-2.0；2024-11 的 issue #4257 里一位成员说是 Apache-2.0，写这个文件的维护者只说“保留原许可证”、以后会写清楚，至今没改，源文件也没有许可证头。另外它是 View，会话模型假定本机子进程 |
| jackpal/Android-Terminal-Emulator | Apache-2.0，但已归档，README 说开发已结束 |
| xterm.js 放在 WebView 里 | 能用（Acode 这么做），但不是原生，也违背“不用 WebView”

还没核实的：`org.jetbrains:markdown`（只看了 README 的徽章）的许可证；以上库都还没实际编过、跑过，性能的说法来自各自的 README。第 3、4 步接入时补上，写进 `docs/mobile.md`。

**Android 的终端：termlib，退路是 libghostty-vt**（2026-12-17 调研）。看了 15 个开源的 Android SSH 和终端应用用的终端组件：Termux 的库最多（TabSSH、ReTerminal、Visual Code Space 等，多数应用本身是 GPL），ConnectBot 和 Haven 用 termlib，chuchu（MIT，Compose 的 SSH 客户端）和 expo-libghostty（MIT）用 libghostty-vt 经 JNI，Acode 用 WebView 里的 xterm.js。

- termlib 的原生部分是 libvterm（C）加一个 C++17 的 JNI 文件。我们只用 Maven 上的 AAR，不 vendored 源码，C++ 不进我们的树；“我们自己写的代码不用 C++”的规则不受影响。许可证清单里列 termlib（Apache-2.0）和 libvterm（MIT）。
- 退路：libghostty-vt 经 JNI，和桌面同一个终端内核（CI 里已经用 Zig 编它，多加 Android 的 ABI），自己写 Compose 的画布、输入法和选中；可以参考 expo-libghostty 的 Kotlin View 和 chuchu 的渲染（都是 MIT，借了代码要致谢）。termlib 停更或接口不合用时再走这条路。

**高亮：用我们自己的 `src/syntax`**（2026-12-17 用户定）。手机上看代码本来就不常见，不值得为它引入别的高亮库。client 按（文件，版本）算出着色区间交给原生，三端配色和词法一致，用户的语言文件（`syntaxes/*.json`）也能用上；对话里的代码块、文件预览、diff 用同一套。查看代码因此不需要编辑器库，只有到了编辑（P2）才引。

## 后台和推送

- 切到后台后连接会断（iOS 几秒就挂起应用）。回到前台时 client 按资源的版本重新同步：先显示显示缓存里的旧内容并标“同步中”，到了再淡入。
- **显示缓存**放在应用的缓存目录，有字节上限（定成常量，到上限按 LRU 丢），只存首屏要的东西（环境、项目、会话列表、最近打开的会话的末尾一页），系统清掉也不影响正确性。
- **推送先不做**（2026-12-18 用户定）。以后做时是一个**单独的通知服务**，不放进中转平台（ycode-platform）：中转平台用户可以自己部署、地址可以换，而推送服务的地址和 APNs / FCM 的凭据在打包上架时就写进应用，部署不了第二份。推送里只放“某个环境有会话在等你”，不放内容。由主机告诉通知服务“要通知谁”，用户在手机上开关。Android 不想依赖 Google 的话可以选 UnifiedPush。要 Apple 开发者账号的 APNs 密钥和 Firebase 项目，由用户提供。在那之前，只在应用打开时提醒。

## 安全

- 设备身份（libnpf 的私钥、钉住的主机公钥、离线直连密钥）：libnpf 写在它的 `data_dir` 里，先放在应用私有目录并开文件保护（iOS 首次解锁后才可读、不进备份；Android 应用私有存储、不进自动备份）。**第 17 批的 A 改放 Keychain / Keystore**：环境目录里的直连密钥由应用存进 Keychain，C 库经回调取；libnpf 的身份要给它加存储钩子（见“评估”）。不进日志和崩溃报告。
- 配对链接和分享码是秘密：扫到或粘贴后立即用掉，不进剪贴板历史以外的地方，不写日志。
- 主机这边照旧：设备表里能看到手机，能撤销；撤销后手机给出“已被移出”并清掉这个环境的本地数据。
- 局域网直连在 iOS 上要声明 `NSLocalNetworkUsageDescription`，系统会问一次。
- 出口合规：应用用了加密（Noise、mbedTLS），上架时按标准加密如实申报。

## 约束照旧

CLAUDE.md 的性能、上限、不阻塞、健壮性约束对手机端同样适用，换成手机上的写法：

- 列表用 `List` / `LazyColumn`，只建可见的行；对话的条目在内存里只留一个窗口，滚远了释放。
- 主线程上处理一次变化不超过 1 ms；解码 JSON 快照如果超了，改成增量（client 给出变化的那几条）或者放到后台线程。
- client 的每个队列、缓存、缓冲都有上限和计数，和桌面一样能在测试里断言。
- 数据没到时不出空白帧：有旧内容先保留，原来就是空的出骨架，内容到了淡入。
- 界面上不写英文字面量：文案从 `src/ui/lang/locales/` 的 `.ftl` 生成（iOS 的 String Catalog、Android 的 `strings.xml`），手机专有的文案放进同一套 `.ftl` 的单独文件（`mobile.ftl`）。
- 名字写法：显示名 YCode；手机应用的标识是 **`best.yai.ycode`**（iOS 的 bundle id、Android 的 applicationId；2026-12-18 定：按持有的域名 yai.best 反写，第一次传到 App Store Connect / Google Play 后不能再改），桌面应用照旧 `dev.ycode.app`（不上 Mac App Store，不冲突）；深链接 `ycode://`。

## 测试

- **client**：`tests/unit/` 的单元测试，加 `tests/fuzz/` 的 fuzz target（快照拼装、命令 JSON、配对链接）。用带 mock agent 的桌面 `ycoded` 当主机，写一个不带界面的 C 测试把 P0 的流程走一遍：配对、列项目、新会话、流式、审批、停止。
- **应用**：iOS 用 XCTest 和 XCUITest，Android 用 JUnit 和 Compose 的 UI 测试。模拟器经直连连本机的 `ycoded`，数据目录是临时目录，带 mock agent，不碰用户的东西。
- 截图要看：小屏（iPhone SE、窄的 Android）和大屏、深色和浅色、几十上百个会话和长对话、弹出键盘时。
- 真机最后跑：经平台中转、换网络（Wi‑Fi 切到蜂窝）、切后台再回来。

## 待核实（动手前）

- libnpf 0.9.28 加我们的补丁在 iOS 和 Android 上能不能编、能不能跑（它的 README 写着支持这两个平台）；iOS 上 UDP 和后台挂起的表现。
- 上表里每个库的 LICENSE 文件。
- `ui/res.c` 和 `ui/env.c` 移进 client 时，桌面要改哪些地方；`proto/link.c` 的“家”能不能干净地变成可选。
- 现在配对时的权限档由谁定、在哪里传；手机默认 FULL 要改主机的哪一处。
