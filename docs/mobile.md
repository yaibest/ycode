# 手机端：实现

设计在 [`design/mobile/mobile.md`](design/mobile/mobile.md)，计划是[第 17 批](plans/17-mobile.md)。这里写做成了什么样、和设计不同的地方、怎么测。

## 第 1 步：验证（2026-12-17，通过）

不改现有代码，只把客户端要的最小一套（`src/base/*.c`、`proto` 的 `msg wire items route hold bridgeline zc chan platform`、`os/fs.c`、`ui/link_npf.c`，加 libuv、libnpf、yyjson、zstd、Monocypher）用一个几十行的 `main` 编成命令行程序：直连主机，发 `CMD_HELLO`，打印收到的 `EV_HELLO` 和 `EV_PROJECT`。程序和 CMake 在 `tmp/mobile-spike/`（不进版本管理，用完即弃；正式的构建是第 3 步）。

主机：临时数据目录，mock agent，一个项目；`ycode remote enable --port 47555 --host 127.0.0.1`，`ycode remote key` 取直连密钥。

| 在哪 | 怎么跑 | 结果 |
|---|---|---|
| 本机 macOS | 直接跑 | 连上，`EV_HELLO` 25 ms，route `npf` |
| iOS 模拟器（iPhone 16 Pro，iOS 26.5 SDK，最低 17.0，arm64） | `xcrun simctl spawn <设备> spike 127.0.0.1 …`（模拟器和本机共用网络） | 连上，`EV_HELLO` 49 ms |
| Android 模拟器（API 35 的 arm64 镜像；NDK 28.2，`ANDROID_PLATFORM=android-26`） | `adb push` 后 `adb shell /data/local/tmp/spike 10.0.2.2 …`（`10.0.2.2` 是本机的 127.0.0.1） | 连上，`EV_HELLO` 47 ms |

体积（去掉符号）：iOS 模拟器 2.3 MB，Android arm64 1.3 MB，都包括 libnpf、mbedTLS、libuv、zstd。

**踩到的一处**：libuv 的 `src/unix/process.c` 用到 `posix_spawn*`，bionic 只在 API 28 起声明它们，`android-26` 编译报“未声明的函数”。libuv 在 Android 上运行时本来就不走 posix_spawn（`uv__spawn_init_posix_spawn` 里 `posix_spawn_works` 在 Android 上一直是 0，用 fork），只是代码里写了名字。所以不改源码，只给 Android 上的 libuv 目标加 `__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__`（NDK 提供：比最低 API 新的函数声明成弱符号）。第 3 步的正式构建照这样做。

**libnpf**：上游代码里已有 iOS（`TARGET_OS_IPHONE`）和 Android（`__ANDROID__`）的分支，加上本仓库的补丁 0001–0005 两边都编过、握手通过，没有要改的。

**这一步没验证到的**（留到有应用外壳时，第 4、5、7 步）：

- 应用沙盒里的行为：`simctl spawn` 起的进程不在应用沙盒里，iOS 的“本地网络”权限提示和沙盒里的数据目录没有走到。
- 切后台：命令行进程不会被挂起，iOS 挂起应用后 libnpf 的线程和 UDP 套接字怎么恢复要在真的应用里看。
- Android 8（API 26）的真实运行：只有 API 35 的镜像，编的是 API 26 的目标。
- 经平台中转（这一步只走了直连）。

## 第 2 步：C 客户端库（2026-12-17）

### 层和文件

`src/client/` 是新的一层（`tools/check-deps.sh` 认它）：可以用 base、proto、text、syntax、os；`ui/` 可以用它；它不碰 core、ui、CUI。文件表在 `src/client/client.h`。

| 文件 | 做什么 | 谁用 |
|---|---|---|
| `res.c`（从 `ui/` 搬来） | 资源的副本：订阅、宽限、缓存、版本、重连 | 桌面窗口和手机 |
| `link_npf.c`（从 `ui/` 搬来） | 经 libnpf 连远程 core（直连、平台） | 桌面窗口和手机 |
| `api.c` | `include/ycode_client.h` 的实现：自己的线程和 libuv loop、收件箱、用着的视图和它们的文档 | 手机 |
| `store.c` | 手机自己存的环境目录 | 手机 |
| `model.c` | 项目、会话、条目的读模型 | 手机 |
| `views.c` | 视图的 JSON 文档 | 手机 |
| `cmds.c` | 应用发来的 JSON 命令翻成 `CMD_*` 或客户端自己的操作 | 手机 |

搬 `res.c` 时只改了两处文字：core 给的原因（`core-…` 的 id）和“键太多”原来直接翻译成界面语言，现在经 `ui_res_text_hook` 交给调用方：桌面的 `main.c` 给翻译函数，手机不给，id 原样交给应用去翻。

两边共用的纯函数放进 proto：`proto/envroute.c`（直连路线 `direct:<主机>:<端口>:<密钥>`、平台路线 `npf:<平台>:<编号>`、配对链接 `ycode://pair/<平台>/<编号>/<码>`），桌面的 `ui/env.c` 改用它们，原来的 `sscanf` 和手写的解析去掉了。

CMake：`ycode_client` 是静态库（base、proto、`os/fs.c`、`src/client/` 加 libnpf、libuv、yyjson、zstd、Monocypher），Windows 上不编。`YCODE_CLIENT_ONLY=ON` 时只配置它（CUI、core、界面都不进来），给第 3 步的交叉构建用。

### 接口

`include/ycode_client.h`（`YCC_API_VERSION 1`）：

- `ycc_open(选项)`：数据目录、设备名、版本、唤醒回调。一个进程一个；第二次打开返回 NULL。打开后如果目录里有“当前环境”就自己连上。
- `ycc_cmd(json)`：命令，见下表。到上限（`YCC_INBOX_MAX` 256 条在等）时返回 false。
- `ycc_use(键)` / `ycc_drop(键)`：屏幕上显示哪些视图，按次数计（两个界面用同一个键也行），上限 `YCC_USED_MAX` 256。
- `ycc_changes(...)`：自上次以来文档变了的键；`ycc_view(键)` 取一份文档的拷贝和它的版本。
- `ycc_stats()`：计数（帧、发布次数、内容没变而没发布的次数、收件箱、视图字节数、事件、内存里有内容的条目峰值、脏键溢出、资源的键数和缓存字节），测试里断言。

**线程**：库自己一个线程跑 libuv 的 loop，libnpf 的链接另一个线程。和应用的线程之间只有两样东西，都在同一把锁下：收件箱（应用发的命令），和“用着的视图”表（每个键的计数、最后一份文档、版本、变没变）。文档在锁外拼，拼好了在锁里换上。core 来的事件只在 loop 上处理。唤醒回调只在“变了的键”从无到有时调一次，应用回主线程后一次取完。

**一帧**：收件箱或链接有动静、或资源的宽限到期时跑一次：对每个用着的键先告诉读模型要哪些资源（会话的索引、显示的条目所在的页），然后 `ui_res_frame_end` 订阅和退订，没被用到的条目内容释放（`cmodel_trim`），再把“用着且脏”的键重新拼。拼出来和上一份字节相同就不升版本、不报变化（第 2 步的端到端里 74 次里 8 次是这样）。

### 视图

键按屏幕分，每份文档是一个对象，`"v": 1`（`YCC_VIEW_FORMAT`）。字段只加不删；删字段或改含义时升 `v`。

| 键 | 内容 |
|---|---|
| `app` | `link {state: none/connecting/up/down/stuck, status, failed, env}`、`host`（core 的 hello：machine、os、build、scope…）、`toasts [{id, tone, text}]`（最多 16 条，旧的先丢）、`attached`、`notifier` |
| `envs` | `envs [{id, name, kind: direct/platform, addr（直连只给主机和端口，不给密钥）, platform, known, last_at}]`、`platforms [{id, name}]`、`current` |
| `projects` | `projects [{id, name, path, tile, running, waiting, review, errors}]`，按 core 给的顺序 |
| `threads:<项目>` | `threads [...]`（最新的在前，最多 `YCC_THREADS_LISTED` 2000 条，`more` 是没列出的条数；子 agent 自己的会话不列） |
| `thread:<id>` | 会话的字段（标题、agent、状态、错误、分支、等你的数量、轮数、当前轮开始时间、未看、置顶 / 归档 / 稍后、`ask {seq, title, options, detail}`）加上 `indexed`、`count`、`page_items`（64）、`last_seq`、`configs`（agent 的选项，ACP configOptions 原样）、`queue`、`usage` |
| `page:<id>:<n>` | 第 n 页 64 条的 `entries [{seq, kind, status, resolved}]`（不带文字，流式时不变） |
| `item:<id>:<seq>` | 一条条目：kind、status、`loaded`，有内容时 `text`、`title`、`input`、`output`、`detail` |
| `agents` | agent 目录（`RK_AGENTS` 原样） |

**为什么按条目分**：流式回复时每批 token 只让正在长的那一条（`item:…`）变，`page:…` 和 `thread:…` 不变，应用在主线程上只解一份小文档。

**字符串不是 UTF-8 时**：agent 的输出、程序的原话不一定是 UTF-8，而 Swift 和 Kotlin 的 JSON 解码器只收 UTF-8。写文档时不合法的字节一个换成一个 U+FFFD（`views.c` 的 `utf8_fixed`；fuzz 第一次跑就找到了这个，原来是 abort）。

### 命令

`{"op": …}`，`cmds.c` 翻译，应用看不到 `CMD_*` 的编号。

| 发给 core | 发给客户端自己 |
|---|---|
| `prompt {thread, text, files?}` | `pair {link, name?}`：配对链接，平台要先导入 |
| `new_thread {project, agent, text?, files?, options?, worktree?}` | `platform_add {config}`、`platform_forget {id}` |
| `stop {thread}`、`force_stop {thread}` | `env_add_direct {name?, host, port, key}` |
| `permission {thread, seq, option}`（null：取消） | `env_connect {id}`、`env_disconnect {}` |
| `set_config {thread, id, value}` | `env_remove {id}`、`env_rename {id, name}` |
| `mark {thread, what: pin/archive/snooze, value}`、`seen {thread, turn}` | `toast_done {id}` |
| `rename_thread {thread, title}`、`add_project {path}`、`queue {thread, action, id?, text?}` | |

出错（字段不对、没连上、环境不存在）都变成 `app` 里的一条提示，文字是 `ycc-…` 的 id。

### 和设计不同的地方

- **环境目录的文件格式不和桌面共用**：设计说把 `core/remote/envs.c` 的格式抽进 proto 两边共用。核下来手机和电脑从不读对方的文件，共用只省几十行，却要改 core。所以手机用自己的 `environments.json`（`store.c`），两边共用的只是路线和配对链接的解析（`proto/envroute.c`）。
- **命令的结果不按请求号回**：协议里没有通用的请求号（只有个别命令带 `seq`），设计里的 `ycc_cmd(json, req)` 去掉了 `req`。结果从视图里看（会话出现、审批消失），出错是 `app` 里的提示。以后协议加了请求号再补。
- **读模型新写，没有拆桌面的 `ui/model.c`**：照评估做的。手机的读模型约 600 行，只处理 P0 要的 20 种事件。

### 上限

| 常量 | 值 | 到了怎样 |
|---|---|---|
| `YCC_ENVS` / `YCC_PLATFORMS` | 64 / 16 | 再加时报错 |
| `YCC_STORE_FILE_MAX` | 512 KB | 更大的文件当作没有 |
| `YCC_PROJECTS` / `YCC_THREADS` | 512 / 8192 | 多出的不收，计数（`projects_dropped`、`threads_dropped`） |
| `YCC_TOASTS` | 16 | 丢最旧的 |
| `YCC_DIRTY` | 256 | 之后当作全部都脏（计数 `dirty_overflows`），不会漏 |
| `YCC_INBOX_MAX` / `YCC_USED_MAX` | 256 / 256 | `ycc_cmd` / `ycc_use` 返回 false |
| `YCC_CMD_MAX` | 1 MB | 拒绝 |
| `YCC_THREADS_LISTED` | 2000 | 只列最新的，`more` 说少了几条 |
| 条目内容 | 只有用着的视图要的那几页 | 一帧没用到就释放（`items_loaded_peak` 看峰值；端到端里是 6） |

### 测试

- `ycode_client_unit`（`tests/client/test_client.c`，74 项）：路线和配对链接的边界、命令的合法和不合法、环境目录写下再读回、身份钉住、读模型按事件变化以及脏键（一个 token 只让它那一条脏）、条目内容的释放、提示的上限、非 UTF-8、脏键溢出。`tests/run.sh` 在单元测试之后跑它。
- `ycode_clientcheck`（`tests/client/clientcheck.c`）：只经 `ycode_client.h`，对 `tests/run.sh` 第 29 组里那个开了直连的主机（mock agent）走完 P0：加直连环境并连上、列项目、新建会话、答审批、等这一轮结束、按页和条读到流式回复、慢的一轮里停止、关闭、再打开自己连回。本机一次：连上 57 ms，停止 1.3 s（mock 的慢回复按块检查取消），关闭 2 ms。
- fuzz：`fuzz_envroute`（路线、配对链接）、`fuzz_client`（命令；以及任意种类、编号、字符串、索引和页的事件喂给读模型，再写出所有视图，每份必须是 JSON、上限成立）。两个都跑了 `tools/fuzz.sh 60`；`fuzz_client` 找到的非 UTF-8 输入留在 `tests/fuzz/corpus/client/invalid-utf8`。

## 第 3 步：交叉构建（2026-12-17）

`tools/build-client.sh [ios] [android] [--debug]`（不给参数时两个都编）：每个平台用 `YCODE_CLIENT_ONLY=ON` 单独配置根目录的 CMake，只编 `ycode_client`，再把它和它链接的静态库（libnpf 和它的 mbedTLS、AnLiu，libuv、yyjson、zstd、Monocypher）合成一个。

| 产物（`build-client/out/`） | 内容 | 大小（Release，2026-12-17） |
|---|---|---|
| `YcodeClient.xcframework` | iOS 17 起：真机 arm64、模拟器 arm64；`Headers/` 里有 `ycode_client.h` 和 module map（Swift 里 `import YcodeClient`） | 各约 3.5 MB |
| `android/<abi>/libycode_client.a`、`android/include/` | arm64-v8a、x86_64，API 26 | 各约 28 MB（NDK 默认带 `-g`，打包时去掉） |

- iOS 用 `xcrun libtool -static` 合并；Android 用 llvm-ar 的 MRI 脚本（`addlib`），因为不同目录里有同名的目标文件（`util.c.o`），`ar x` 会互相覆盖。
- NDK 依次找 `$ANDROID_NDK_HOME`、`$ANDROID_HOME/ndk`、Homebrew 的 `android-commandlinetools/ndk`、`~/Library/Android/sdk/ndk`，取版本最新的。
- Android 上 libuv 加 `__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__`（第 1 步的原因），写在根目录 CMake 的 `ycode_client` 那一段。
- `tools/check-cross.sh` 加了 `-Iinclude`（它检查 `src/` 下所有 `.c`，包括 `src/client/`）。

**验证**：用产物和公开头文件把 `tests/client/clientcheck.c` 链接成两个平台的命令行程序，在模拟器里对本机开了直连的主机（mock agent）跑完 P0：

| 在哪 | 连上 | 停止 | 关闭 | 结果 |
|---|---|---|---|---|
| iOS 模拟器（`simctl spawn`） | 67 ms | 1.23 s | 2 ms | 全部通过，重新打开后自己连回 |
| Android 模拟器（`adb shell`，主机 `10.0.2.2`） | 20 ms | 1.25 s | 3 ms | 全部通过，重新打开后自己连回 |

做法（以后改到 client 时照着再跑一次）：

```
tools/build-client.sh
O=build-client/out; SIM=$O/YcodeClient.xcframework/ios-arm64-simulator
xcrun -sdk iphonesimulator clang -arch arm64 -mios-simulator-version-min=17.0 -std=c99 -I$SIM/Headers \
    -Ithird_party/yyjson/src tests/client/clientcheck.c $SIM/libycode_client_all.a -o /tmp/cc-iossim
xcrun simctl spawn <设备> /tmp/cc-iossim 127.0.0.1 <端口> <密钥> <模拟器里的数据目录>
$NDK/toolchains/llvm/prebuilt/*/bin/aarch64-linux-android26-clang -std=c99 -I$O/android/include -Ithird_party/yyjson/src \
    tests/client/clientcheck.c $O/android/arm64-v8a/libycode_client.a -llog -o /tmp/cc-android
adb push /tmp/cc-android /data/local/tmp/cc && adb shell /data/local/tmp/cc 10.0.2.2 <端口> <密钥> /data/local/tmp/ccdata
```

主机照 `tests/run.sh` 第 29 组：临时数据目录带 mock agent，`ycode remote enable --port <端口> --host 127.0.0.1`，加一个项目，`ycode remote key` 取密钥。

CI 还没加这两个目标（要 macOS 上的 Xcode 和 NDK），记在“还没做”里。

## 第 4 步：C 库补齐第一版（2026-12-17）

### 新的视图

都是 core 现成资源的视图：用着时订阅，资源来了拼成 JSON。每份带 `state`（`loading` 还没有、`ready`、`error` 加 `error` 原因；出错时之前的内容还在）和 `refreshing`。

| 键 | 资源 | 内容 |
|---|---|---|
| `dir:<root>:<path>` | `RK_DIR` | `entries [{name, kind: dir/file/link_dir/link_file/broken, ignored}]`，最多 `YCC_DIR_ENTRIES` 5000，`more` |
| `file:<root>:<path>` | `RK_FILE` | `kind`（text / image / large / binary）、`size`、`language`、`kinds`（着色种类的名字表）、`lines [{t, k}]`，`k` 是一行的着色 `[起, 止, 种类, …]`，偏移按 UTF-16（两个应用的字符串都按它索引）；最多 `YCC_PREVIEW_LINES` 3000 行、`YCC_PREVIEW_BYTES` 512 KB，超过 `truncated` |
| `changes:<thread>:<n>` | `RK_CHANGES` | 第 n 轮改了的文件 `files [{status, added, removed, staged, path}]` |
| `wchanges:<root>` | `RK_CHANGES`（n 0） | 文件夹相对 HEAD 的改动（工作区） |
| `diff:<thread>:<n>:<path>`、`wdiff:<root>:<path>` | `RK_DIFFFILE` | `hunks [{old_start, new_start, lines [{t: ' '/'+'/'-', s}]}]`，`text/linediff` 算，上下文 3 行，相交的合成一块；最多 `YCC_DIFF_LINES` 4000 行，`truncated`；`added` / `deleted` 是新文件或删掉的文件 |
| `files:<root>:<query>` | `RK_FILEINDEX` | 模糊匹配（`text/fuzzy`）最好的 `YCC_FILES_FOUND` 50 个；没有查询时是前 50 个。索引扫两遍（先记分数和序号，再取路径），内存只和结果数有关；最多看 `YCC_INDEX_SCAN` 20 万条 |
| `agentopts:<agent>` | `RK_AGENTOPTS` | 草稿的选项（ACP configOptions 原样） |
| `pick` | `RK_AGENTOPTS`（`pick:`） | 上次选的 agent |
| `browse:<path>` | `RK_BROWSE` | 添加项目时主机的文件夹：`dir`、`folders`、`hidden`、`more` |
| `term:<root>:<idx>` | （终端） | `open`、`exited`、`status`、`why`、`received`、`waiting`（没读的字节）、`dropped` |

`thread:<id>` 补上了 `root`（文件、终端用它）和 `worktree_name`。

**什么时候重拼**：资源型的键不靠回调，每帧用着时算一个签名（资源的版本、状态、是否在刷新），和上次拼它时不同就重拼；所以“加载中 → 出错 → 重试中”也会变。

**着色**：`src/syntax` 逐行（`yc_syn_line`），语言按文件名和第一行（`yc_syn_detect_first_line`）。为此 `ycode_client` 链上了 `text` 和 `syntax` 的 core 那一半，iOS 的库从 3.5 MB 涨到约 4.1 MB。

### 终端

终端是字节流，不是 JSON 视图，`ycode_client.h` 单独一组：`ycc_term_open(root, idx, cols, rows)`、`ycc_term_input`、`ycc_term_resize`、`ycc_term_close`、`ycc_term_read`。`term:<root>:<idx>` 视图用来被唤醒：有新字节时它变，应用再去读。

- `client/term.c`：每个终端一个环（`YCC_TERM_KEEP` 1 MB，就是 core 的信用），记 `received`（收到的末尾偏移）、`taken`（应用读到哪）、`acked`。loop 写、应用读，在这个文件自己的一把锁下；锁里不做大块分配（环在锁外分配）。
- **背压**：应用读了才回 `CMD_TERM_ACK`（每过 `YC_TERM_ACK_STEP_REMOTE` 8 KB 一次，读完时也回一次），所以应用不读（切到后台）时 core 停在信用那里，不会无限堆积。环满时丢最旧的并计数（有信用在不该发生）。
- **重发和缺口**：链接回来后带着 `received` 重新 `CMD_TERM_OPEN`，core 只补缺的；重复的部分跳过。core 那边的环已经越过时出现缺口：跳过，之前没读的也丢掉（环保持一段连续的字节），计数。
- **输入**：经收件箱按顺序发；同一个终端连续的输入合成一条（最多 64 KB），打字快于 loop 处理时不会占满收件箱。
- 最多 `YCC_TERMS_MAX` 16 个终端（所有文件夹合计）。

### 附图片

`ycc_attach(thread, project, seq, kind, name, data, len)`：二进制直接进收件箱（交出所有权，不复制第二次），loop 发 `CMD_ATTACH_IMAGE`；结果在 `app` 视图的 `attached`（seq、路径或原因）。kind 0 PNG、1 太长的文字（存成 .txt）、2 任意文件（带名字）。最多 20 MB（`YC_ATTACH_MAX`）。照片交给库之前由应用转成 PNG。

### 收件箱

改成带类型：JSON 命令、附件、终端的打开 / 输入 / 改尺寸 / 关闭 / ACK，按发出的顺序在 loop 上执行。键的长度上限 `YCC_KEY_MAX` 从 96 改到 600（键里会有文件路径）。

### 测试

- `ycode_client_unit` 107 项：多了终端环（重发、别的代、缺口、分段读、超过信用、读完时 ACK、结束、满了、关闭）和每种资源视图（含格式坏掉的输入：diff 的长度超过数据时什么也不出、不越界读）。
- `ycode_clientcheck` 多了：列出文件夹、预览 `README.md`、这一轮的改动（找不到时退到工作区的）、`mock-output.txt` 的 diff、搜 `readme`、开终端执行 `echo ycc-term-$((6*7))` 看到 `ycc-term-42`、`exit` 后报告结束、附一段文字拿回路径。
  | 在哪 | 连上 | 终端出结果 | 停止 |
  |---|---|---|---|
  | 本机 | 345 ms（主机的 core 刚重启） | 1.4 s | 1.26 s |
  | iOS 模拟器 | 71 ms | 4.5 s | 1.24 s |
  | Android 模拟器 | 41 ms | 3.6 s | 1.26 s |

  终端那一步的时间主要是主机上起登录 shell。
- `fuzz_client` 的事件里加了这几种资源（含内嵌 NUL 的 diff）和终端数据（任意偏移、别的代）、退出；跑了 `tools/fuzz.sh 60`。找到浏览文件夹时文件夹名没过 UTF-8 修正（输入留在 `tests/fuzz/corpus/client/browse-not-utf8`）。视图万一写不出来，现在给一份 `{"error":"ycc-view-unwritable"}` 而不是 abort；fuzz 里这算失败。
- `tests/run.sh` 第 29 组 34 项通过。

## 第 5 步：iOS 第一版（进行中，2026-12-17）

### 工程

- `apps/ios/project.yml` 是源头：XcodeGen（MIT，开发时的工具，不进应用）生成 `YCode.xcodeproj`。工程一起提交，因为钉住依赖的 `Package.resolved` 在它里面；改工程只改 `project.yml` 再 `xcodegen generate`，不手改工程。
- 依赖钉死：MarkdownView 3.0.0、SwiftTerm 1.99.6（许可证和它们带进来的包见设计的“第三方库”；2026-12-17 又核了一遍，都是 MIT、Apache-2.0、BSD）。C 库是 `build-client/out/YcodeClient.xcframework`，Swift 里 `import YcodeClient`。
- iOS 17 起，只做 iPhone；不签名（`CODE_SIGNING_ALLOWED=NO`，模拟器用）。
- 命令行构建不要给 `-sdk iphonesimulator`：SwiftTerm 的构建插件要一个本机的工具，强制 SDK 时它编不出来。要加 `-skipPackagePluginValidation -skipMacroValidation`：

```
tools/build-client.sh ios && cd apps/ios && xcodegen generate
xcodebuild -project YCode.xcodeproj -scheme YCode -destination 'platform=iOS Simulator,id=<设备>,arch=arm64' \
    -derivedDataPath ../../build-ios/dd -skipPackagePluginValidation -skipMacroValidation build
```

### 结构

| 文件 | 做什么 |
|---|---|
| `Client/Client.swift` | 包住 `ycode_client.h`：每个视图键一个可观察的 `Doc`，界面只观察自己用到的键（流式时只重画那一条）；`.uses(键…)` 在出现时订阅、消失时退订，键变了就换；唤醒后回主线程用 `ycc_next_change` 一个个取完；数据目录在 Application Support，不进备份，首次解锁后可读 |
| `Client/Strings.swift` | 文字：读 `strings.json`，放变量、按复数选；`L()` 也认 core 的 `\x01<id>\x1f…` 格式（参数是 id 时也翻译） |
| `App/YCodeApp.swift` | 三个标签、各自的导航栈和路线（`Route`）、深链接 `ycode://pair`、`ycode://platform`、离开 30 分钟回收件箱、提示 |
| `UI/Lists.swift` | 收件箱（`inbox`）、会话行（左滑允许 / 拒绝或归档，长按置顶 / 稍后 / 归档）、项目列表、项目的会话 |
| `UI/Conversation.swift` | 对话页：按页、按条懒加载；用户消息、Markdown 回答、思考、工具行（点开看输入输出）、计划清单、审批卡、输入框（agent · 模型 · 思考、权限、发送 / 停止）、右上角菜单 |
| `UI/Switch.swift` | 切换面板、草稿式新会话（标题就地换项目，发出后换成新会话） |
| `UI/Pages.swift` | 改动和 diff、文件和搜索（长按“在对话里引用”）、预览（`src/syntax` 着色）、终端（SwiftTerm，自带 Esc / Ctrl / 方向键的键盘附件）、设置 |
| `UI/Theme.swift` | YCode 色调（深浅两套）、状态色、着色种类的颜色 |

C 库为此加了：`inbox` 视图（所有项目的会话分好组，`count_waiting` / `count_running`）、`topts:<thread>:<agent>`（agent 没在跑的会话的选项，这时没有 `EV_CONFIG`）、`ycc_next_change`（一次取一个键：原来那个二维数组的接口导进 Swift 是个 600 元的元组）。

### 文字

`tools/gen-mobile-strings.py` 从 `src/ui/lang/locales/<语言>/mobile.ftl`（手机自己的）和 `core.ftl`（core 发的 id）生成 `apps/ios/YCode/Resources/strings.json`（以后 Android 也用同一份），用的是 `tools/gen-i18n.py` 的解析器，规则和检查一样；`gen-i18n.py` 跳过 `mobile.ftl`。系统的权限提示从同一处生成 `en.lproj` / `zh-Hans.lproj` 的 `InfoPlist.strings`；Info.plist 声明了 en 和 zh-Hans，系统自己的文字（返回）也跟着语言。`tests/run.sh` 查两者是不是最新的。

### 调试和测试

- `YCODE_DIRECT=<主机>:<端口>:<密钥>`：启动时加上这台直连主机（只给模拟器和测试用）；`YCODE_OPEN=thread|changes|files|preview:<路径>|diff:<路径>|terminal|draft`（调试构建）：收件箱到了以后打开最新那个会话的那一页，截图用；`YCODE_DUMP=1`（调试构建）把订阅和载入的文档打到控制台。用 `simctl launch` 时加 `SIMCTL_CHILD_` 前缀。
- `apps/ios/YCodeUITests`：XCUITest 对着带 mock agent 的主机：打开草稿、打字、发送、等审批卡、点允许、看到回答（10.5 s）。`TEST_RUNNER_YCODE_DIRECT=… xcodebuild test …`，截图在结果包的附件里。
- 截图看过（iPhone 16 Pro，深色）：收件箱、对话（Markdown、代码块、计划清单、工具行、翻译过的“已停止。”）、改动、文件、预览、终端、草稿。

### 踩到的

- `LazyVStack` 里没有高度的视图不算“出现了”：订阅挂在一个空页上时，页的数据永远不来。空页先放骨架。订阅也不能挂在 `ForEach` 上（没有元素时没有视图）。
- `ScrollView([.vertical, .horizontal])` 的内容比屏幕小时会居中：预览要给 `minWidth` / `minHeight` 和左上对齐。

### 第 5 步后半（2026-12-17）

- **代码块的着色**用 `src/syntax`：C 库加了 `ycc_highlight(语言, 代码)`（纯函数，任何线程；输出和 `file:` 的行一样，最多 `YCC_SNIPPET_LINES` 1000 行、128 KB），围栏里的词先当语言名找，找不到当扩展名（`py`、`ts`、`sh`）。应用用 MarkdownView 的 `MarkdownCodeBlockStyle` 换掉它自带的代码块（带语言名和复制按钮），结果按（语言，代码）缓存最近 64 段。和文件预览、桌面是同一套颜色。
- **流式的回答**用 MarkdownView 的 `StreamingMarkdownReader`：文字变长时只重新解析末尾；条目结束后 `finishStreaming`。条目的内容到了淡入（0.2 s）。
- **取数据限流**：两次取变化之间至少 80 ms（流式时一秒三十多批 token，画约 12 次）；库会一直标着变了的键，中间的变化不会丢。
- **附图片**：输入框的 ＋ 里选相册（`PhotosPicker`，最多 4 张），转成 PNG 交给 `ycc_attach`；主机给回路径（`app` 的 `attached`）以前显示成转圈，之后是附件的小块（可以去掉），发送时作为 `files` 带上；草稿也一样（`new_thread` 的 `files`）。
- **扫码配对**：设置里“扫二维码”，AVFoundation 只认 QR，扫到 `ycode://pair/...` 或 `ycode://platform/...` 就交给库，和粘贴一样；没有相机（模拟器）时说明改用粘贴。
- **连接状态**：没连上时收件箱顶上一条：正在连接哪台电脑、为什么没连上，或者还没选电脑。
- **关于**：版本和开源许可证。`tools/gen-third-party-licenses.py` 也写 `apps/ios/YCode/Resources/THIRD-PARTY-LICENSES.txt`：ycode 的 `NOTICE`、C 库里编进去的部分（libuv、yyjson、Monocypher、zstd、libnpf、AnLiu、Mbed TLS、Winc），和 `Package.resolved` 里的全部 Swift 包；包的许可证原文存在 `apps/ios/licenses/`（从钉住的版本复制）。`--check` 两份一起查。
- **图标**：`apps/ios/icon/ycode-icon-ios.svg` 是 `packaging/icons/source/ycode-icon.svg` 的图块和图形，满幅、方形、没有透明（iOS 自己加圆角，App Store 不收带透明的），渲染成 `Assets.xcassets` 的 1024 px 一张。
- **core 的文字**：会话的标题、错误、审批的标题、条目的文字用 `coreText()`：只翻译 `\x01` 开头的（新会话在第一条消息以前的标题就是 `core-new-thread`），别的原样（agent 说的话恰好像一个 id 也不当它是）。

**截图看过**：iPhone 16 Pro 深色和浅色的收件箱（63 个会话、3 个等你）、浅色的对话、iPhone SE（3 代）上的收件箱、对话、预览（审批卡的三个按钮放得下）、代码块的着色、长的流式回答。

**量过**：mock agent 的 stream（约 10 s、每 30 ms 一块、最后约 2.4 KB）显示在对话页时，应用进程占一个核的 20–30%（模拟器，M 系列的 Mac），回答完后 0；加了 80 ms 的限流后约 23%，降得不多：大头在 Markdown 的排版，不在取数据。以后再压的方向：已经结束的段落单独成一个视图，只让最后一段跟着长。常驻内存约 190 MB（调试构建，模拟器）。

**UI 测试**：`testDraftPermissionAnswer` 12.1 s 通过（流式组件也能被它读到）。

### 第 5 步剩下的

- 附图片和扫码没有自动测试（模拟器没有相机；相册要点系统的选择器）：真机时手动走一遍（第 7 步）。
- iPad、横屏的对话页没专门做（终端可以横屏）。

## 还没做

- CI 里编 iOS 和 Android 的产物、在模拟器里跑 `clientcheck`。
- “整个会话改了什么”：core 只有按轮（`RK_CHANGES` 的 n）和工作区（n 0）两种；界面上的“这一轮 / 整个会话”先做成“这一轮 / 工作区”，要真的按会话累计时 core 加一种资源。
- 文件预览里的图片（`RK_IMAGE`）和 1 MB 以上的文件（`RK_FILEBODY`，或按范围取）。
- 终端的环每个 1 MB 一次分配好；以后改成按需长大。
- 显示缓存（离线时先显示上次的内容）、平台配对的真实走一遍（现在只测了直连）、切后台再回来：第 7 步。
