# 手机端：实现

设计在 [`design/mobile/mobile.md`](design/mobile/mobile.md)，计划是[第 17 批](plans/17-mobile.md)。这里写做成了什么样、和设计不同的地方、怎么测。

## 第 1 步：验证（2026-12-17，通过）

不改现有代码，只把客户端要的最小一套（`third_party/ybase/src/base/*.c`、`proto` 的 `msg wire items route hold bridgeline zc chan platform`、`os/fs.c`、`ui/link_npf.c`，加 libuv、libnpf、yyjson、zstd、Monocypher）用一个几十行的 `main` 编成命令行程序：直连主机，发 `CMD_HELLO`，打印收到的 `EV_HELLO` 和 `EV_PROJECT`。程序和 CMake 在 `tmp/mobile-spike/`（不进版本管理，用完即弃；正式的构建是第 3 步）。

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

**一页的版本号只往上走**（2026-12-31）：两个应用都留着每个键最后一份文档，离开那一页以后也留着，版本号不同才重新读（`Client.swift`、`Client.kt` 的 `load`）。所以 `ycc_view` 的版本是整个库共用的一个计数，不是每个键各数各的：原来一个键放掉再用会从 1 数起，新文档的号可能正好等于手里旧的那份，那一页就一直显示旧内容，直到下一次变化（查到的例子：断开再连上同一台电脑，远程桌面那两个入口一直停在“还不知道”）。`ycode_clientcheck` 每读一次都检查同一个键的版本没有变小。

**电脑上的 core 换了一个**（2026-12-31；`EV_HELLO` 的 epoch 和上次不同）：新 core 的条目版本从 1 数起。读模型保留手里的内容，把版本清成 0，并丢掉旧的条目页（`ui_res_drop_copies(RK_PAGE)`，和窗口的 `ui/model.c` 同一做法）。少一样，旧的都会压住新的：只差版本时连新索引里的“已处理”都不收，只差页时旧页在新页到之前填回去，审批一直停在“等回答”。`test_client.c` 的 `test_new_core` 两样分开测；`ycode_clientcheck` 的 “the core started again” 是真的：审批等着时 `kill -9` 掉 core，再起来，手机上那条要变成已处理。

**手里的页比索引短**（2026-12-29）：页（`RK_PAGE`）不跟着会话变，只在要的时候算。刚打开的会话先预取最后一页，`rows:` / `item:` 晚一点才用上，这中间到的条目内容会被 `cmodel_trim` 释放；手里那一页是条目还少的时候取的，里面没有它。`page_fill` 把“页里没有、内容也不在”的条目也算过期，再要一次。以前只比页里有的那几条，这样的条目就一直是骨架，直到离开会话再进来：Android 的 `ownTools` 找不到 `own-card` 就是它。单元测试是 `test_short_page`。

### 视图

键按屏幕分，每份文档是一个对象，`"v": 1`（`YCC_VIEW_FORMAT`）。字段只加不删；删字段或改含义时升 `v`。

| 键 | 内容 |
|---|---|
| `app` | `link {state: none/connecting/up/down/stuck, status, failed, env}`、`host`（core 的 hello：machine、os、build、scope…）、`toasts [{id, tone, text}]`（最多 16 条，旧的先丢）、`attached`、`notifier` |
| `envs` | `envs [{id, name, kind: direct/platform, addr（直连只给主机和端口，不给密钥）, platform, known, last_at}]`、`platforms [{id, name}]`、`current` |
| `projects` | `projects [{id, name, path, root, tile, running, waiting, review, errors, group, members}]`，按 core 给的顺序。`group` 是项目组；它才有 `members [{id, root, name}]`，`root` 0 是已经从项目列表里拿掉的 |
| `threads:<项目>` | `threads [...]`（最新的在前，最多 `YCC_THREADS_LISTED` 2000 条，`more` 是没列出的条数；子 agent 自己的会话不列） |
| `thread:<id>` | 会话的字段（标题、agent、状态、错误、分支、等你的数量、轮数、当前轮开始时间、未看、置顶 / 归档 / 稍后、`ask {seq, title, options, detail}`）加上 `indexed`、`count`、`page_items`（64）、`last_seq`、`configs`（agent 的选项，ACP configOptions 原样）、`queue`、`usage` |
| `page:<id>:<n>` | 第 n 页 64 条的 `entries [{seq, kind, status, resolved}]`（不带文字，流式时不变） |
| `item:<id>:<seq>` | 一条条目：kind、status、`loaded`，有内容时 `text`、`title`、`input`、`output`、`detail`；YCode 自己的工具和别的会话发来的消息另有 `own`、`cards`（见下面“YCode 自己的工具”） |
| `agents` | agent 目录（`RK_AGENTS` 原样） |

**为什么按条目分**：流式回复时每批 token 只让正在长的那一条（`item:…`）变，`page:…` 和 `thread:…` 不变，应用在主线程上只解一份小文档。

**字符串不是 UTF-8 时**：agent 的输出、程序的原话不一定是 UTF-8，而 Swift 和 Kotlin 的 JSON 解码器只收 UTF-8。写文档时不合法的字节一个换成一个 U+FFFD（`views.c` 的 `utf8_fixed`；fuzz 第一次跑就找到了这个，原来是 abort）。

### 命令

`{"op": …}`，`cmds.c` 翻译，应用看不到 `CMD_*` 的编号。

| 发给 core | 发给客户端自己 |
|---|---|
| `prompt {thread, text, files?}` | `pair {link, name?, config?}`：配对链接；手机还没有这个平台时带上 app 取来的平台配置，id 和链接里的对不上就拒绝（`ycc-pair-platform-mismatch`） |
| `new_thread {project, agent, text?, files?, options?, worktree?}` | `platform_add {config}`、`platform_forget {id}` |
| `stop {thread}`、`force_stop {thread}` | `env_add_direct {name?, host, port, key}` |
| `permission {thread, seq, option}`（null：取消） | `env_connect {id}`、`env_disconnect {}` |
| `set_config {thread, id, value}` | `env_remove {id}`、`env_rename {id, name}` |
| `mark {thread, what: pin/archive/snooze, value}`、`seen {thread, turn}` | `toast_done {id}` |
| | `reconnect {}`：连接断着时马上再试；`foreground {on}`：应用在前台（断着时马上试、之后每 15 s 一次，见 `docs/remote.md`“重连”） |
| `rename_thread {thread, title}`、`add_project {path}`、`queue {thread, action, id?, text?}` | |
| `bot_answer {id, how: reply/dismiss/accept/refuse, option? 或 text?}`、`bot_memory {bot, id, take}`、`bot_skill_refuse {bot, name, at}`（只有不要；同意要在电脑上看过全文）、`automation_on {id}`（第 21 批） | |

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

`tools/build-client.sh [ios] [android] [--debug]`（不给参数时两个都编）：每个平台用 `YCODE_CLIENT_ONLY=ON` 单独配置根目录的 CMake，只编 `ycode_client`，再把它和它链接的静态库（libnpf 和它的 mbedTLS、AnLiu，libuv、yyjson、zstd、Monocypher）合成一个。2026-12-31 起远程桌面的引擎也在里面，构建交给 yremote-kit 的脚本，Android 的库改名 `libyremote_engine.a`，见“远程桌面和文件”。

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

CI 里 Android 的 12-18 加了（`android.yml`）；iOS 的还没加，记在“还没做”里。

## 第 4 步：C 库补齐第一版（2026-12-17）

### 新的视图

都是 core 现成资源的视图：用着时订阅，资源来了拼成 JSON。每份带 `state`（`loading` 还没有、`ready`、`error` 加 `error` 原因；出错时之前的内容还在）和 `refreshing`。

| 键 | 资源 | 内容 |
|---|---|---|
| `dir:<root>:<path>` | `RK_DIR` | `entries [{name, kind: dir/file/link_dir/link_file/broken, ignored}]`，最多 `YCC_DIR_ENTRIES` 5000，`more` |
| `file:<root>:<path>` | `RK_FILE` | `kind`（text / image / large / binary）、`size`、`language`、`kinds`（着色种类的名字表）、`lines [{t, k}]`，`k` 是一行的着色 `[起, 止, 种类, …]`，偏移按 UTF-16（两个应用的字符串都按它索引）；最多 `YCC_PREVIEW_LINES` 3000 行、`YCC_PREVIEW_BYTES` 512 KB，超过 `truncated` |
| `changes:<thread>:<n>` | `RK_CHANGES` | 第 n 轮改了的文件 `files [{status, added, removed, staged, path}]`；会话在别的文件夹里改的（项目组的成员、附带的工作树）排在后面，`path` 是“文件夹名/路径”，照样能拿去问 `diff:` |
| `wchanges:<root>` | `RK_CHANGES`（n 0） | 文件夹相对 HEAD 的改动（工作区） |
| `diff:<thread>:<n>:<path>`、`wdiff:<root>:<path>` | `RK_DIFFFILE` | `hunks [{old_start, new_start, lines [{t: ' '/'+'/'-', s}]}]`，`text/linediff` 算，上下文 3 行，相交的合成一块；最多 `YCC_DIFF_LINES` 4000 行，`truncated`；`added` / `deleted` 是新文件或删掉的文件 |
| `files:<root>:<query>` | `RK_FILEINDEX` | 模糊匹配（`text/fuzzy`）最好的 `YCC_FILES_FOUND` 50 个；没有查询时是前 50 个。索引扫两遍（先记分数和序号，再取路径），内存只和结果数有关；最多看 `YCC_INDEX_SCAN` 20 万条 |
| `agentopts:<agent>` | `RK_AGENTOPTS` | 草稿的选项（ACP configOptions 原样） |
| `pick` | `RK_AGENTOPTS`（`pick:`） | 上次选的 agent |
| `browse:<path>` | `RK_BROWSE` | 添加项目时主机的文件夹：`dir`、`folders`、`hidden`、`more` |
| `term:<root>:<idx>` | （终端） | `open`、`exited`、`closed`（被某个窗口关掉的，标签该去掉；`false` 是自己退出的）、`status`、`why`、`received`、`waiting`（没读的字节）、`dropped` |
| `terms:<root>` | `RK_TERMS` | `terms`：这个文件夹正在跑的 shell，电脑窗口开的也在内，每个 `idx`、`num`（名字后面的数字，1 不显示）、`at`（起在另一个 root 里的是那个 root：项目组的成员、附带的工作树；0 是这个文件夹自己）、`run`（运行配置名，`""` 是 shell）；要看别处开的终端就打开它的 `idx`，新开一个就挑不在里面的 `idx` |

`thread:<id>` 补上了 `root`（文件、终端用它）和 `worktree_name`。

**什么时候重拼**：资源型的键不靠回调，每帧用着时算一个签名（资源的版本、状态、是否在刷新），和上次拼它时不同就重拼；所以“加载中 → 出错 → 重试中”也会变。

**着色**：`src/syntax` 逐行（`yb_syn_line`），语言按文件名和第一行（`yb_syn_detect_first_line`）。为此 `ycode_client` 链上了 `text` 和 `syntax` 的 core 那一半，iOS 的库从 3.5 MB 涨到约 4.1 MB。

### 终端

终端是字节流，不是 JSON 视图，`ycode_client.h` 单独一组：`ycc_term_open(root, idx, cols, rows)`、`ycc_term_open_at(root, idx, at, cols, rows)`、`ycc_term_input`、`ycc_term_resize`、`ycc_term_close`、`ycc_term_read`。`term:<root>:<idx>` 视图用来被唤醒：有新字节时它变，应用再去读。

- `client/term.c`：每个终端一个环（`YCC_TERM_KEEP` 1 MB，就是 core 的信用），记 `received`（收到的末尾偏移）、`taken`（应用读到哪）、`acked`。loop 写、应用读，在这个文件自己的一把锁下；锁里不做大块分配（环在锁外分配）。
- **`ycc_term_open_at`**（2026-12-24）给刚做出来、里面还是空的终端视图用，两个应用都用它：先丢掉库里留着的这个终端，从头接上，core 把它那边的环重新发一遍，于是切到别的 shell 再切回来，原来的输出还在（`ycc_term_open` 从库里留着的地方接着，已经被上一个视图读走的就不会再来）。`at` 是新 shell 起在哪个 root：项目组的成员，0 是 `root` 自己；已经在跑的不受它影响。断线重连带着同一个 `at`。
- **背压**：应用读了才回 `CMD_TERM_ACK`（每过 `YC_TERM_ACK_STEP_REMOTE` 8 KB 一次，读完时也回一次），所以应用不读（切到后台）时 core 停在信用那里，不会无限堆积。环满时丢最旧的并计数（有信用在不该发生）。
- **重发和缺口**：链接回来后带着 `received` 重新 `CMD_TERM_OPEN`，core 只补缺的；重复的部分跳过。core 那边的环已经越过时出现缺口：跳过，之前没读的也丢掉（环保持一段连续的字节），计数。
- **输入**：经收件箱按顺序发；同一个终端连续的输入合成一条（最多 64 KB），打字快于 loop 处理时不会占满收件箱。
- **应答**（2026-12-21）：终端模拟器对 shell 查询的自动应答（光标位置、设备属性、颜色、模式报告、焦点）发 `CMD_TERM_INPUT` 带 `seq` 1，不算打字，不会把 shell 的尺寸从正在用的窗口那里抢走，不持有尺寸时由 core 丢掉（见 search-git-terminal.md 的“自己发生的事不算在用”）。分得清的应用用 `ycc_term_reply`；SwiftTerm 的 `send` 把按键和应答一起给，所以 `ycc_term_input` 按字节的形状认：整段都是应答（`client/term.c` 的 `ycc_term_looks_reply`：`CSI ? / > … c`、`CSI … $ y`、`CSI ? … u`、`CSI … n`、`CSI … t`、`CSI I` / `CSI O`、`CSI 行;列 R`（`CSI 1;2..16 R` 除外，那是带修饰键的 F3）、任何 OSC、DCS）才算；应答和按键不合成一条。
- **被关掉**：电脑上的窗口关掉一个终端时，`EV_TERM_EXIT` 带 i2 1，`term:` 视图的 `closed` 为真，应用把它的页或标签去掉；自己退出的照旧显示结束和输出。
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
| `UI/Lists.swift` | 首页“总控”（`inbox`，见下）、会话行（左滑允许 / 拒绝或归档，长按置顶 / 稍后 / 归档）、项目列表、项目的会话（页面和 sheet 共用 `ProjectThreadsList`） |
| `UI/Conversation.swift` | 对话页：按页、按条懒加载；用户消息、Markdown 回答、思考、工具行（点开看输入输出）、计划清单、审批卡、输入框（agent · 模型 · 思考、权限、发送 / 停止）、右上角菜单 |
| `UI/Switch.swift` | 切换面板、草稿式新会话（标题就地换项目，发出后换成新会话） |
| `UI/Pages.swift` | 改动和 diff、文件和搜索（长按“在对话里引用”）、预览（`src/syntax` 着色）、设置 |
| `UI/Terminal.swift` | 终端（SwiftTerm，自带 Esc / Ctrl / 方向键的键盘附件），标题是切换、新开、关闭的菜单 |
| `UI/Groups.swift` | 项目组：从 `projects` 视图找一个文件夹是哪个组、哪个成员 |
| `UI/Theme.swift` | YCode 色调（深浅两套）、状态色、着色种类的颜色 |

**首页“总控”**（2026-12-17 真机试用后改，原来的“全部 / 等你 / 运行中”分段加一长串最近会话不好用）：最上面是电脑卡片（当前电脑、连接状态，点开切换电脑或去设置添加；下面四个数：项目、会话、运行中、可用的 agent），然后是和桌面 Dock 一样的四类：等你、出错、运行中、待验收，有才出这一组，每组显示最新 3 条，多的点组标题或“全部 N 个会话”用 sheet 看全组；再往下按项目分组（项目的顺序，只列有会话的），每个项目显示最新 3 条（置顶的在前，归档的不算），点项目标题或“全部 N 个”用 sheet 看这个项目的全部会话，sheet 里点一条就关掉 sheet 打开会话。数据全在 C 的 `inbox` 视图里：`waiting` / `error` / `running` / `review` 各最多 `YCC_INBOX_GROUP`（50）条、`count_*` 是全部的数，`projects[]` 每个带 `count`、桌面摘要的四个数和最新 `YCC_INBOX_RECENT`（3）条，`count_projects` / `count_threads`。分类和 Dock 一致：有请求的是等你；否则出错；否则在跑；否则没看过的（`unseen`，不含归档）是待验收。

**电脑的名字**：桌面在“设备和远程”里可以给这台电脑起名（`remote.name`，留空用系统的主机名去掉 `.local`），core 的 `EV_HELLO` 的 s1 带上 `name`（`yc_computer_name`）。手机的环境目录多了 `named`：用户在手机上改过名就是 true，之后不再跟电脑的名字走；没改过的每次连上都换成电脑说的名字（`ycc_store_seen`）。旧文件没有这个字段时，名字是默认的（路线或直连的主机地址）就当没改过。改了名字已经连着的设备要重连才看到。

C 库为此加了：`inbox` 视图（所有项目的会话分好组，`count_waiting` / `count_running`）、`topts:<thread>:<agent>`（agent 没在跑的会话的选项，这时没有 `EV_CONFIG`）、`ycc_next_change`（一次取一个键：原来那个二维数组的接口导进 Swift 是个 600 元的元组）。

### 文字

`tools/gen-mobile-strings.py` 从 `src/ui/lang/locales/<语言>/mobile.ftl`（手机自己的）和 `core.ftl`（core 发的 id）生成 `apps/ios/YCode/Resources/strings.json`（以后 Android 也用同一份），用的是 `tools/gen-i18n.py` 的解析器（它转用 YKit 的 `third_party/ykit/tools/gen-i18n.py`），规则和检查一样；`gen-i18n.py` 跳过 `mobile.ftl`。系统的权限提示从同一处生成 `en.lproj` / `zh-Hans.lproj` 的 `InfoPlist.strings`；Info.plist 声明了 en 和 zh-Hans，系统自己的文字（返回）也跟着语言。`tests/run.sh` 查两者是不是最新的。

### 调试和测试

- `YCODE_DIRECT=<主机>:<端口>:<密钥>`：启动时加上这台直连主机（只给模拟器和测试用）；`YCODE_OPEN=thread|changes|files|preview:<路径>|diff:<路径>|terminal|draft`（调试构建）：收件箱到了以后打开最新那个会话的那一页，截图用；`YCODE_DUMP=1`（调试构建）把订阅和载入的文档打到控制台；`YCODE_STALL=<秒>`（调试构建，最多 10）：草稿发出去后主线程停这么久，主机这段时间说的一起到。用 `simctl launch` 时加 `SIMCTL_CHILD_` 前缀。
- `apps/ios/YCodeUITests`：XCUITest 对着带 mock agent 的主机（`tools/android-test.sh --host-only` 起的就行，但主机上**先要有一条会话**：`YCODE_OPEN` 打开的是“最新那个会话”的页，空的主机上这些测试全部等不到）：打开草稿、打字、发送、等审批卡、点允许、看到回答（10.5 s）。`TEST_RUNNER_YCODE_DIRECT=… xcodebuild test …`，截图在结果包的附件里。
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
- **配对链接带平台地址**（2026-12-17 真机扫码时发现手机没有平台配置就配不上）：电脑的分享码链接后面加 `?a=<平台服务器的主机>`（`core/remote/host.c` 的 `pair_address`，443 端口不写），旧的解析照样认（`yc_pair_link` 不管 `?` 之后）。手机扫到、粘贴或打开链接都走 `Client.openLink`：链接里的平台手机还没有、又带着 `a`，就取 `https://<a>/.well-known/ycode-platform.json`（20 秒、最多 256 KB），把配置随 `pair` 交给库；库只在配置的 id 就是链接里的平台时才导入（`ycc_store_add_platform_as`），所以地址给错或被换掉也冒充不了别的平台。取不到就照常配对，库说先导入平台。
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

### 会话页 v4（2026-12-17，真机试用后改）

设计稿 `research/ycode-手机端会话页v4.html`（本地，不进版本管理）。和设计稿不同的两处是用户定的：工具行照桌面的做法（不做“整轮折成一行 + 步骤 sheet”），配色先用系统默认。

- **配色**：`Theme` 全部换成 UIKit 的语义色（`systemBackground`、`secondarySystemGroupedBackground`、`label` / `secondaryLabel` / `tertiaryLabel`、`secondarySystemFill`、`separator`，强调色是系统蓝，状态色是系统的橙、红、绿、蓝）；列表回到系统原生的分组样式（去掉了自定的列表背景）；外观默认“跟随系统”。语法着色的颜色还是原来那套。主题系统以后再做。
- **工具行**（`third_party/yagent/src/present/toolrow.c`，把桌面 `chat.c` 的 `tool_phrase` / `tool_group` 移进 C 库，两个手机应用共用）：条目视图多一个 `row`：`tk`（ACP 种类）、`verb`（桌面 `chat.ftl` 的文案 id，正在 / 已经；跑完的命令没有动词，只写命令）、`arg`（对象，或 agent 自己写的标题）、`about`（详情里命令的说明，有就代替动词和对象）、`shimmer`、`mark`，以及详情给的退出码、中断、耗时、编辑的 +/−、读了第几行、搜到几个、抓取的状态码。页视图里连续两条以上的工具是一组：组的第一条带 `run`（条数、正在跑的那条的 seq、失败几条、按句子顺序排好的各种类计数 `[文案 id, n]`、做得最多的种类），其余带 `in_run`；一组只在一页之内（64 条），跨页的算两组。用户消息带 `secs`（这一轮的秒数，core 记在用户条目的 status 里），每一轮最后一条带 `end`（轮次、秒数；最后一轮要等会话不在跑才有，状态变化时把最后一页标脏）。条目内容到了时也把所在的页标脏（组的计数要看内容里的种类）。文案：`tools/gen-mobile-strings.py` 从 `chat.ftl` 只取工具行用到的那几条（`CHAT_IDS`），不整份带上。
- **iOS 的画法**（`UI/Conversation.swift`）：行是“种类图标 + 动词（弱色）+ 对象”，右边弱色的附加信息，能展开时有箭头；运行中的文字上一道扫光（`Shimmer`，`TimelineView` 画，1.6 s 一趟）；组跑着时显示正在跑的那条，跑完是汇总句（最多两行），点开子行缩进一级、左边一条竖线；展开一条工具：命令完整显示、编辑的 diff（12 行折叠）、输出（12 行，跑着时取最后 12 行）。思考是一行“思考”，正在流的那条是扫光的“思考中…”；一轮在跑、末尾没有别的在动时，末尾也是扫光的“思考中…”。每轮末尾右边小字“用时 2 秒”，是回答时左边有复制、分享。最后一轮改了文件时对话末尾一张改动卡（文件、+/−，点文件进 diff，超过 3 个收起）。
- **标题栏**：返回钮不带上一页的标题（`toolbarRole(.editor)`），左对齐两行（标题；项目 · agent · 工作树，在跑 / 等你时加一个彩色的词），右边新会话和“更多”（看的：改动、文件、终端；会话的：置顶、稍后；停止、归档）。
- **审批卡**：等审批时换掉输入框（从底部滑上来）：“请求权限 · 还有 N 个在等”、请求的标题、详情（代码框，最高 96 点，里面滚）、agent 给的选项（第一个是实心主按钮），底下一行“告诉 X 怎么做”和小号的“拒绝”：写了字再拒绝，字作为下一条消息发出（在跑时照常排队）。
- **输入框**：左边 ＋、权限盾牌（agent 有模式选项或是 ACP 的 agent 时才有；样子随模式：默认线框、非默认半填、全部放行红色、代答开着绿色），在跑且驱动能插话（Claude、Codex）时一个“排队 / 插话”的切换（`prompt` 命令带 `steer`，对应 `CMD_PROMPT` 的 i1）；右边 agent 的标志 + “模型 · 思考”、上下文小环（80 % 以上橙、95 % 以上红）、发送（跑着且没写字时是停止，停不下来时变强制停止）。在跑时边框上一道光转圈，颜色随时间变（桌面输入框的流光）。
- **三张 sheet**：模型（这次会话报的模型和说明、思考的分段控件、“换成别的 agent”：新命令 `set_agent`，对应 `CMD_SET_AGENT`；在跑时只读）；权限（agent 自己的模式，全部放行标红；ACP 的 agent 另有一组“由 YCode 代为同意”，即 `set_config` 的 `_auto`，不算一种模式）；上下文（已用 / 窗口、百分比、费用；Claude、Codex 有“压缩对话”，发 `/compact`）。选项名都过 `coreText`（以前露出了 `core-mode-…` 这样的 id）。
- **新会话草稿**：空白页中间一句“想让 agent 做什么？”，输入框上方：电脑（多于一台时）、项目、工作树开关；agent 在模型 sheet 里选；草稿里选的模型、思考、模式记在草稿里，发第一条消息时作为 `new_thread` 的 `options` 带过去（以前草稿里改选项是发给 0 号会话，什么也不发生）。
- **总控的行**：一行标题，第二行是项目和一件事（请求、错误、运行中、多久以前）；状态改成右边的小标记（手、转圈、红色感叹号、蓝点；置顶、工作树也是小图标）；组标题是小圆点 + 名字 + 数量。

自测：UI 测试 `testToolRows`（mock 的 “tools with detail”，`TEST_RUNNER_YCODE_PROMPT` 可以换成 “paced tools with detail”）截运行中、审批、跑完、展开组四张；真机截图用 `testDeviceShots`（设了 `TEST_RUNNER_YCODE_SHOTS=1` 才跑，不发任何东西）。`ycode_client_unit` 加了工具行（时态、命令、agent 自己的标题、详情、子 agent 的步数）和组、`secs`、`end` 的检查。

- **和窗口一致的状态**（2026-12-17）：会话显示着、应用在前台时照窗口的规则（`ui/view.c` 的 `notifications`）：这一轮结束后发“已看过”（`seen`，即 `CMD_THREAD_SEEN`，每个轮次一次），有待验收的那一轮就发“已验收”（新命令 `reviewed`，即 `CMD_REVIEWED`）；进入会话、它在显示时跑完一轮、从后台回到前台都会判断。为此 C 库的读模型记下了会话的待验收（`EV_SUMMARY` 的 s4，`yc_review_get`），会话视图多一个 `review`（轮次、文件数、+/−）。core 存着这两样，桌面的列表、Dock 和别的设备都跟着变（测过：打开会话后数据库里它的 `review` 清空、`seen_turn` 变成当前轮次）。还补了：排队的消息画在对话末尾（虚线气泡，长按立即发送、编辑、删除；停住时一行“继续”，即 `queue` 的 `resume`），“更多”里的重命名（`rename_thread`）。

还没做：一轮跑完后的“回退到这一轮”；草稿里的代答开关；模型 sheet 换 agent 后选那个 agent 的模型（现在只换 agent）；横跨两页的工具组合成一组。

### 性能（2026-12-17，真机经平台中转实测）

**怎么量**：UI 测试 `testPerfOpenScroll`（`TEST_RUNNER_YCODE_PERF_THREAD=<会话 id>`，真机或模拟器都能跑；`YCODE_NOLOOK` 让它不标已看过，可以拿真实的会话量）：先连上、停在首页，再打开那个会话，读应用里的探针（调试版的一个看不见的无障碍元素 `perf-probe`：会话页出现到第一批条目、第一条正文、真数据（不是缓存）各多少毫秒，画了几次骨架，`link` 视图里的往返时间、资源从要到第一次到的分位数、显示缓存的命中）；然后往上连续快速翻 10 次，用 XCTest 的 `scrollDecelerationMetric` 量掉帧（掉帧指标只有真机有）；最后重启应用再打开一次（缓存热的时候）。调试版的 `YCODE_PERF=1` 每秒打印订阅、取文档的次数和耗时；`YCODE_PLAIN=1` 把回答画成纯文字（对照实验）。

**改之前**（iPhone 16 Pro，经平台中转，香港；对照是模拟器本机直连）：

| | 313（984 条） | 244（4074 条） |
|---|---|---|
| 进会话到第一批条目（真机 / 直连） | 3.9 s / 0.49 s | 3.0 s / 0.33 s |
| 翻 10 次：掉帧时间比、次数 | 3.4 ms/s、1 | 35–46 ms/s、3–4 |
| 翻的时候画骨架的次数 | 190 | 220–260 |

结论：等的时间几乎都在中转那一段（同样的数据直连 0.3–0.5 s）；数据量不是原因（244 的索引 130 KB，313 只有 31 KB 却更慢）。滚动掉帧不是 Markdown（回答改成纯文字后一样：38 ms/s）：是条目滑进屏幕才去要内容、到了从固定 18 点的骨架撑开、整页 64 条一起建出来。等的时候页面上什么都不画（全黑）。手机连局域网直连没连上（60 s），流量全走中转。

**改了**：
- **显示缓存**（`client/viewcache.c`）：视图的数据齐了（`ycc_view_ready`）就把文档存到 `<数据>/viewcache/<电脑>-<键的哈希>.json`（第一行是键；只存 `thread:`、`rows:`、`page:`、`item:` 里会话打开时会看到的最后两页（`ycc_view_keep`）、`inbox`、`projects`、`threads:`、`agents`、`agentopts:`、`topts:`；同一个键最多 3 s 写一次，视图不用了时再写一次最后的样子；单个最多 256 KB，总共 24 MB、4000 个，按最近使用淘汰；删掉电脑时它的一并删掉）。用到一个视图而数据还没到时，先给缓存里的那份，带 `"cached": true`，真的来了就换掉。应用对缓存的文档不做“已看过 / 已验收”。
- **不黑屏**：会话还什么都没有时立刻画一段骨架；每一条的骨架按索引里的字节数和行数估高（用户消息是气泡、回答按约 30 字节一行、工具行 28 点），内容到了不再整块跳。
- **少一次往返**：打开会话时，按摘要里的条目数，最后一页的内容和索引一起要（预取的优先级，让索引先到：两页都按可见的优先级一起要时，244 的索引反而晚了一倍，长输出的页比索引大得多）。
- **预取**：用到一页时，前后两页也订上（预取的优先级）。
- **订阅留久一点**：手机上资源不用以后 30 s 才退订（`ui_res_set_grace`，桌面仍是 2 s），刚离开又回来的会话不用再走一趟。
- **小块**：新视图 `rows:<会话>:<n>` 每份 16 条（`YCC_ROWS`），应用按它分块，滑到一块只建 16 条（以前一页 64 条一起建）。工具组按整个索引判断，跨块的仍是一组（以前跨页就断成两组），展开状态放在整个会话上。（试过把条目直接放进会话的 `LazyVStack` 或每页一个嵌套的 `LazyVStack`：在底部锚定的滚动区里条目一条都没建出来，页面空白，所以没用。）
- **连接的计数**：新视图 `link`：路径、传输往返、ping、资源从要到到的分位数（首次 / 刷新）、res 的键数和缓存、显示缓存的文件数和命中。

- **对话倒过来放**（聊天应用的做法）：滚动区上下翻转、每一行再翻回来，最新的在内容的开头（偏移 0），不再靠“锚在底部”。原因（真机 iOS 27 上量的）：长会话按估高算出来的内容有 14 万多点高（244 号），锚在底部时最末尾那段一行都没建出来，页面全黑，直到手动一滑；`defaultScrollAnchor(.bottom, for: .sizeChanges)` 和手动 `scrollTo` 都没用。翻转后导航栏要自己的背景色（系统以为内容在顶），iOS 26 起要关掉滚动区的边缘模糊（`scrollEdgeEffectHidden`，翻转后它盖满了整个对话）。（iOS 18.6 的模拟器上锚在底部能显示，所以一开始没发现。）

**改之后**（模拟器本机直连，244 号，冷的）：第一批条目 0.33 → 0.23 s，第一条正文 0.38 → 0.28 s，真数据 0.1 s；翻 10 次只写了 99 个缓存文件。

**真机经中转（同一台 iPhone 16 Pro，iOS 27）**：

| | 244 改前 | 244 改后 | 313 改前 | 313 改后 |
|---|---|---|---|---|
| 冷打开：看到条目 | 3.0 s（全黑） | 3.2 s（先出骨架） | 3.9 s | 1.6 s |
| 冷打开：真数据 | — | 2.6 s | — | 1.6 s |
| 重开（缓存热）：看到内容 | 同冷打开 | **0.19 s** | 同冷打开 | **0.18 s** |
| 翻 10 次：掉帧时间比 / 次数 | 35–46 ms/s / 3–4 | **0 / 0** | 3.4 ms/s / 1 | **0 / 0** |

中转本身很不稳定：同一个小时里传输往返 0–636 ms、ping 3–2590 ms，冷打开时真数据到达在 1.6–6.5 s 之间。所以冷打开的秒数主要看中转，改不到；看得到的变化是：不再黑屏（骨架马上出来），重开立刻是上次的内容，滚动不掉帧。

### 子 agent 和后台任务（2026-12-17，分支 ycode/mobile-activity）

桌面的做法见 `docs/subagents.md`（活动条、旁边打开的子线程、后台任务的输出和停止）；手机上是**一张 sheet，里面跳转**（用户定的）：输入框上方一条活动条，点开是 sheet 的列表，点子 agent 在 sheet 里进到它的对话，点后台任务进到输出页；对话里点子 agent 那一行，打开的是同一种 sheet，直接停在它的对话上；子 agent 的对话里再点开别的也在这张 sheet 里推进，不叠第二张。core 不用改，数据都已经有了。

- **C 库**：读模型记下 `EV_SUMMARY` 的 blob（`cm_thread.bg`，最多 64 KB）和子线程对应父线程的哪一行（`parent_seq`，`EV_THREAD` 的 seq；子线程来了把父线程的会话视图和那一行标脏）。会话视图多了 `background`（id、种类、描述、能否停止、有没有输出、上限、开始）、`background_ended`（刚结束的：怎么结束的 `YC_BG_END_*`、起止）、`subagents`（那一行、状态、起止、步数、token、描述、当前一步、它的子线程 `thread`），以及 `parent`、`parent_seq`（子线程只读）；`thread_fields` 带 `bg_tasks`、`bg_agents`（在跑的后台任务、子 agent 个数）。条目视图里子 agent 那一行带 `child`。新视图 `bgout:<会话>:<任务>`（`RK_BGOUT`，输出末尾）、`bgcmd:<会话>:<任务>`（`RK_BGCMD`，完整命令）；用着 `bgout:` 时每秒要一次（`ycc_view_use` 里 `ui_res_refresh`，api.c 每秒排一帧）。新命令 `bg_stop`（`CMD_BG_STOP`）。“运行中”照窗口的 `row_running`：会话自己在跑，或者还有后台任务、子 agent 在跑（总控的“运行中”一组、行上的转圈都按这个）。
- **iOS**（`UI/Activity.swift`）：`ActivityBar`（“2 个子 agent 运行中 · 1 个后台任务”，有才出现，有在跑的时候扫光）；`ActivityPresenter` 管 sheet 开没开和里面的路径（`go`：没开就打开到那里，开着就推进去）；`ActivitySheet`（半高 / 全高，自己的导航栈）；列表 `ActivityList`（子 agent、后台任务、刚结束三组）；`TaskOutputView`（已运行 / 上限、完整命令、输出末尾每秒更新并停在最底下、底部固定的“停止它”：点一次变成红色的“再点一次停止它”，3 秒内再点才停，照桌面）。会话页 `ConversationView(embedded:)`：在 sheet 里时不画自己的活动条和右上的按钮；子线程（`parent` 不为 0）没有输入框，底部一行“子 agent 的对话，只读”，不在 sheet 里时有“回到主会话”；子线程不做“已看过 / 已验收”。标题栏第二行带“· N 个子 agent 运行中”或“· N 个后台任务”。文案用桌面 `chat.ftl` 的 `chat-background*`、`chat-agents-*`、`chat-sub-*`（`gen-mobile-strings.py` 的 `CHAT_IDS`），手机自己的在 `mobile.ftl`。
- **测试**：`ycode_client_unit` 的 `test_activity`（三张表、子线程按那一行找到、只有后台在跑也算运行中、坏掉的行不出事、`bg_stop`），`fuzz_client` 给 `EV_SUMMARY` 喂 blob（行首 `!` / `@`、字段和行）并检查新视图。UI 测试 `testActivity`（mock Claude：`background long` 的后台 shell：活动条、列表、输出、停止问两次、停掉；然后 `subagent`：点那一行在 sheet 里打开子 agent 的对话），测试 host 的 `agents.json` 要有 `mock-claude`（driver claude）。core 记着“上次用的 agent”，一个测试用过 Mock Claude 后，下一个测试的草稿默认就是它：`pickAgent(app, id)` 在草稿里明确选（按 `agent-<id>` 标识，半高的懒列表先滑到它）。
- 顺带修了：`Nav.phase` 里调了主线程的 `Client.cmd`（别的分支合进来的），iOS 编不过，标成 `@MainActor`。

还没做：在 sheet 里时下拉关闭和翻转的滚动区会不会打架，只在模拟器上试过。

### 翻译（2026-12-18，分支 ycode/mobile-activity）

桌面有三种（`docs/chat-review.md` 的“回复翻译”“发送前翻译”“划词翻译”）；手机接了前两种。划词翻译没接：iOS 选中文字时系统菜单里本来就有“翻译”。core 不用改，翻译仍由电脑上的文本任务做（`agent/textjob.c`），用电脑上设置的 agent、模型、思考层级，译文由 core 保存，桌面看到的是同一份。

- **C 库**：读模型记下 `EV_SETTINGS`（`cm_app.settings`，core 只发改过默认值的那些），新视图 `settings`；新命令 `setting_set {key, value}`（`CMD_SETTINGS_SET`，value 是任意 JSON，null 回到默认）。新视图 `tr:<会话>:<条目>:<语言>`（`RK_TRANSLATION`：`{state, text, error, cut, agent, model}`）。新命令 `translate {thread, seq, lang, stop?}`（`CMD_TRANSLATE` 的开始或停止），`send_retry` / `send_original {thread, seq}`（发送前翻译失败的那条：再翻、发原文）。
- **回复翻译**（`UI/Translate.swift`）：每轮最后一条回复的操作行（复制、分享）后面多一个“翻译”：没翻过 → 开始并展开；在翻 → 停止；翻完 → 展开或收起；失败 → 重试。译文在回复下面，左边一条细线，“译文 · 语言 · 模型”、复制，流式 Markdown，第一个字之前是骨架，原文太长只翻了前面时写明。译成的语言：电脑上设了 `translation.language` 就用它，否则手机的语言。展开状态是这个会话页的（`TrShown`）。
- **发送前翻译**：用户消息下面一行状态（条目的 `detail.send`，和窗口一样）：“正在译为英语…”（扫光）、可点开的“已译为英语发出”（展开是“发给 agent 的译文 · 语言”和译文）、“没有翻译，已发送原文”；失败时红字“翻译失败，消息还没有发出去”、core 给的原因，“发送原文”“重试”。开关在设置页的“翻译”一组（`translation.send`，电脑上的设置，连着电脑时才显示），旁边写回复译成什么语言。
- **测试**：`ycode_client_unit` 的 `test_translate`（命令的合法和不合法、settings 视图、tr 视图的键）；`fuzz_client` 检查 `settings`、`tr:` 视图。UI 测试 `testTranslate`：**翻译用的 agent 设成 mock Claude**（调试版的 `YCODE_SETTINGS` 启动时把这些设置写到电脑上：`translation.agent = mock-claude`；不设的话默认是本机真的 Claude Code，会动用真实账号），回复翻译；打开开关后发一条中文消息，点开发出去的译文；`MOCK-FAIL` 的失败后发原文；最后把开关关回去。
- 顺带：设置页的外观默认值和应用的不一致（`dark` / `system`），改成 `system`。

### 计划 17 的 A（2026-12-18，分支 ycode/mobile-next）

- **A1 提问卡片**（`UI/Question.swift`）：agent 的提问（`ask.questions`，C 库解析）在输入框的位置一题一题答，单选选完自动下一题，多选打勾，可写自己的答案（`secret` 时用密文框），“不回答”发 `deny`；答案照 `yc_question_answers` 的格式（`answers:` + 每题 id 对选中的标签和写的字）。UI 测试 `testQuestions`。
- **A2 断线时**：会话页顶上一条“没有连上电脑”（`offline-bar`），输入框照样能写，发送、审批、提问卡片变灰（连上才发：断线时 C 库会丢掉命令）。UI 测试 `testOffline`（直连一个不存在的端口）。
- **A3 没发出的字**（`Client/Drafts.swift`）：按电脑和会话存（新会话按项目），离开页面、应用被系统结束后回来还在；上限照窗口（64 条、合计 128 KB，最久没写的先丢），存在应用的 defaults（R5：未保存的东西归客户端）。UI 测试 `testUnsentKept`。
- **A4 直连密钥进 Keychain**：`ycc_options` 加两个回调 `secret_put` / `secret_get`（`include/ycode_client.h`），C 库存目录时把直连路由的 64 位十六进制密钥交给回调（名字 `ycode.env.<id>`），文件里写成 `direct:<主机>:<端口>:@secret`；读的时候经回调取回，取不到（换了手机恢复备份）这台电脑就不列出，要重新配对；删电脑时一并删密钥；以前写进文件的在打开时就挪走；回调说存不进时照旧留在文件里，不丢。iOS 的 `Client/Keychain.swift`：通用密码，`AfterFirstUnlockThisDeviceOnly`（后台唤醒时读得到，不进备份和 iCloud）。模拟器的构建改成本地签名（`CODE_SIGN_IDENTITY "-"`），不签名时模拟器的 Keychain 一律拒绝（那时走“留在文件里”）。libnpf 的设备身份还在它的 `data_dir`（文件保护、不进备份），要放进 Keychain 得给 libnpf 加存储钩子，先不做。测试：`ycode_client_unit` 的 `test_secrets`（假的 Keychain：挪走、读回、删除、丢了就不列出）。
- **标为未读 / 已读**（2026-12-25）：`mark` 的 `what` 多了 `unread`（1 / 0），和窗口同一条规则（`canMarkUnread`）。iOS 在行的长按菜单和对话页右上角菜单里，Android 在多选栏的 ⋮ 和对话页菜单里；在对话页里标的，离开再打开才算看过。电脑上的旧版本不认识它，点了没有反应。
- **A5 已归档、稍后处理**：和窗口的会话列表一样，项目组和“待验收”里不放归档的和稍后处理的（`snooze_until` 不为 0，core 到时清掉），首页底部各一行“稍后处理 N”“已归档 N”（收件箱的 `count_later`、`count_archived`），点开是 sheet 里的列表（新视图 `marked:archived` / `marked:later`：所有项目的，最新的在前，最多 `YCC_THREADS_LISTED`），列表空了显示“这里没有会话”。行的左滑和长按菜单按状态换成“取消归档”“放回列表”。UI 测试 `testPutAway`，单元测试在 `test_model`。
- **A6 “/”命令**：C 库记下会话的命令列表（`EV_COMMANDS`，`cm_thread.cmds`，超过 `YCC_CMDS_MAX` 256 KB 不留），新视图 `slash:<会话>:cmds:<agent>`：有会话自己的列表就用它（`live`），否则是这个 agent 上次的（`RK_AGENTOPTS` 的 `cmds:<agent>`；草稿的会话号是 0）。输入框开头打 `/` 加一个词时，输入框里文字上面出列表（`UI/Slash.swift`），排序照窗口的 `slash_collect`（名字开头相同、名字包含、说明包含；再按组、按名字），最多 60 条，高度跟行数走、到六行后滚动。YCode 自己的照窗口的 `own_command`：`/model`、`/effort` 打开模型 sheet（带参数时交给 agent），`/rename 名字` 改名（只在已有的会话），`/clear` 新建会话；agent 的同名命令这时不列。其余点一下填进“/名字 ”，写完照文字发给 agent。UI 测试 `testSlash`，单元测试在 `test_model`，`fuzz_client` 查 `slash:` 视图。
- **A7 “@”文件**：输入框末尾正在打的词以 `@` 开头（前面是开头或空白，不是邮件地址）时，文字上面列出文件夹里匹配的文件（`files:<文件夹>:<词>`，快速打开那种模糊匹配，core 的文件索引），文件名加灰色的目录，点一下换成“@路径 ”。文件夹：会话的，草稿用项目的（`projects` 视图加了 `root`）。“＋”菜单里的“文件”就是插入一个 `@`。UI 测试 `testMention`。
- **A8 子 agent 等审批**：子 agent 的工具要批准时，请求在主会话的会话里（Claude Code 就是这样问的），子 agent 自己的对话里没有卡片。主会话在等答复时，活动 sheet 的列表顶上和子 agent 的对话底部（只读那一条上面）各有一条“主会话在等你答复”和请求的标题（`UI/Activity.swift` 的 `ParentWaits`），点了关掉 sheet 回到主会话的审批卡片（不在 sheet 里时打开主会话）。mock Claude 加了 “subagent asks”（子 agent 写文件，在主会话里 `can_use_tool`）。UI 测试 `testSubagentWaits`。顺带：审批卡片的选项名没经过 `coreText`，Claude 的“允许一次”显示成了 `core-allow-once`。
- **A9 切后台**：UI 测试 `testBackground`：会话页按 Home 键放到后台 45 秒（超过资源的 30 s 宽限，`YCODE_AWAY` 可改），回来时页面立即还在，断线条消失（连接自己恢复），发一条消息成功。模拟器上通过。真机上跑它、以及 Wi‑Fi 和蜂窝之间切换，要人拿着手机做，还没做（手机不在线）。

### 计划 17 的 B（2026-12-18）

- **B4 加大显示缓存**：内存里离开的视图的副本（`client/res.c`，新的 `ui_res_set_cache`）手机上改成 64 MB、15 分钟（窗口照旧 32 MB、5 分钟），几个会话之间来回切，15 分钟内回来不用再问电脑；盘上的显示缓存（`client/viewcache.h`）改成 96 MB、12000 个文件，会话留最后 4 页（`YCC_KEEP_PAGES`，原来 2 页，一页 64 条），离线时能往回翻得更远；`marked:`、`slash:` 两种新视图也进缓存。

### 计划 17 的 D（2026-12-18）

- **D1 添加项目**（`UI/AddProject.swift`）：项目页右上角“＋”，sheet 里走电脑上的文件夹（`browse:<路径>`，即 `RK_BROWSE`：从电脑的家目录起），上一级、筛选、隐藏文件夹开关、列不完时写还有几个；底部固定“添加这个文件夹”，照窗口先问工作区信任（同一段话），确认后 `add_project`；已经是项目的文件夹直接打开它，不再问。UI 测试 `testAddProject`：调试版的 `YCODE_BROWSE` 让它从测试主机的临时目录起（不会把真的家目录加成项目），第二次跑时那个文件夹已是项目，走“直接打开”。
- **D2 回到这里**：长按自己的消息，菜单里“复制”“回到这里”（agent 回退不到时是“回到这里（重新开始会话）”）。规则照窗口的 `ui_revert_kind`：C 库记下 `EV_CHECKPOINTS`（会话视图的 `revert`：`native`、`fresh`、`handoff`），条目视图给用户消息它开始的是第几轮（`turn`），回到的是前一轮之后；在跑、子 agent 的对话、断线时不提供。确认框照窗口：“回退”“保留文件”“取消”，同一个文件夹里有别的会话在跑时（`revert.folder_busy`）只能“保留文件”并写明原因；确认后发 `revert {thread, turn, keep, fresh}`（`CMD_REVERT`），那条消息回到输入框。消息气泡因此不再能直接选中文字（长按是菜单），复制在菜单里。UI 测试 `testBackHere`。
- **D3 简单编辑**（`UI/Edit.swift`，12-18 定的“简单版”）：文件预览右上角“编辑”，系统的文本框（`UITextView`，等宽、关掉自动更正和智能标点，键盘上方 ⇥ 和收起），颜色用 src/syntax：每次停顿 0.35 s 后在后台线程算（`ycc_highlight` 不碰库的状态），文字没变才按行加颜色属性，不动文字和光标；超过 `YCC_SNIPPET_LINES` 的部分不上色。文字整篇来自新视图 `edit:<文件夹>:<路径>`（和 `file:` 同一个 `RK_FILE`，最多 `YCC_EDIT_BYTES` 512 KB，超过的说明只能看）；保存是新命令 `save_file {root, path, text}`（`CMD_SAVE_FILE`，core 先写临时文件再改名；文字里有 NUL 的拒绝），结果 `EV_FILE_SAVED` 进 `app` 视图的 `saved`，库同时出一个“已保存”或失败原因的提示。记下开始编辑时文件的版本，保存前电脑上的版本变了就先问：“用我的覆盖”“放弃我的，载入新的”“取消”；没改的时候电脑上变了直接载入新的。有没保存的修改时返回先确认。UI 测试 `testEdit`（写一行、保存后查电脑盘上的文件；再在电脑上改它，保存时被问）。
- **D4 跨项目搜会话**：首页下拉出搜索框，打字时首页换成结果（新视图 `find:<词>`：所有项目的会话，标题或项目名包含每个词，不分大小写，归档和稍后处理的也算，和窗口列表的搜索一样；子 agent 的不算；最新的在前，最多 `YCC_FOUND_LISTED` 100 个，再多的写个数让多打几个字）。顺带修了 `Uses`：一开始没有键、之后才有的（这里搜索框从空到有字），以前不会去订阅。UI 测试 `testSearchThreads`。
- **D5 图片和 1 MB 以上的文件**：图片：新视图 `image:<文件夹>:<边长>:<路径>`（`RK_IMAGE`，core 读文件、用 Wuffs 解码并缩到要的边长，最多 `YCC_IMAGE_SIDE` 2048），文档里是尺寸，像素（RGBA8）放在文档旁边，新接口 `ycc_bytes(c, key, &len)` 拷一份给应用（库在构建视图时取 `ycc_view_take_bytes`，按键存一份，丢键时释放）；应用按屏幕宽度乘像素密度要，`CGImage` 显示，双指缩放、双击放大，下面写原图尺寸。1 MB 以上的文本：core 新加资源 `RK_FILEHEAD`（`core/fs/files.c` 的 `yc_res_filehead`，IO 车道，监视所在目录）：只读开头 n 字节（最多 `YC_FILEHEAD_MAX` 1 MB），截在最后一个整行，头一行是“总大小 \t 后面还有没有”，不用把整个文件经中转传过来；库的视图 `head:<文件夹>:<字节>:<路径>` 照 `file:` 着色，应用要 256 KB，上面写“共 N MB，这里只显示开头”。测试：`ycode_client_unit` 的 `test_res_views`（图片的尺寸和像素、少了字节不显示、边长过大不是视图；文件开头的大小和行），`fuzz_client` 查 `image:`、`head:`；UI 测试 `testImagePreview`、`testLargePreview`（测试主机的项目里放了 pic.png 和 2 MB 的 big.log；测试主机改用这个工作树构建的 core）。
- **D6 工作树**（`UI/Worktree.swift`）：库记下 `EV_WORKTREE`（会话视图的 `wt`：`state` 是 none、preparing、ready、failed、missing、deleting、deleted、setup_failed，`error` 是 git 的原话，`merging` 是合并留了冲突），新命令 `worktree {thread, do, all}`（`CMD_WORKTREE`：retry、in_project、recreate、apply（`all` 连未提交的）、update、merge_abort、setup_again、setup_skip）和 `delete_thread {thread, worktree: 0 / 1 / 2}`（`CMD_DELETE_THREAD`），新视图 `wtsum:<会话>`（`RK_WTSUMMARY`：能不能删、未提交的文件数、自己的提交数、被忽略的文件数和字节、几个路径）。应用里：输入框上面一条，工作树在建时“正在创建工作树（分支）”和取消，没建成、文件夹不见了、setup 失败时写明并给出窗口的那几个按钮；⋯ 菜单里一节（工作树的名字）：应用到项目目录、连未提交的改动一起应用、更新到基线，合并有冲突时换成“把冲突交给 agent”（发窗口的那段话）和“撤回合并”，运行中不能点；菜单底部“删除会话”，sheet 照窗口的删除对话框：同时删除工作树（能删时）、未提交的会存进快照、自己的提交和“连分支一起删”、被忽略的文件会一起删掉并列出几个、后台任务会停。窗口的文案直接用（`tools/gen-mobile-strings.py` 现在也取 `composer.ftl` 的 `composer-wt-*`、`views.ftl` 的 `threads-delete-*` 和 `chat.ftl` 的 `chat-worktree-*`）。UI 测试 `testWorktree`（在工作树里开一个会话，看菜单，连工作树删掉）。
  - **删除页有时说“工作树保留：还有别的会话在用”**（2026-12-30 修，同一个 18.6 模拟器上旧应用 5 次里 2 次）：core 一直答的是能删。iOS 的页面把 `wtsum:` 的“加载中”也当成“不能删”，而订阅挂在那一行上：行一换，旧的那行先退掉订阅、新的再订（日志里看得到），新的那次没订上时就停在“加载中”，那句话一直在。现在订阅归整页；`deletable` 不在（还在查、查不出来）时出骨架或写原因，Android 一起改了（窗口本来就分得清；测试 `FlowTest#worktreeDeleted`）。另外 core 在工作树的状态变了时让 `RK_WTSUMMARY` 重算（`worktree.c` 的 `set_state`）：在它还没建好时订阅的，以前一直停在“不能删”；`tests/run.sh` 用帧客户端查这一条（`sub wtsummary`）。
- **D7 换 agent 时连带选模型**：已有会话的模型 sheet 里“Agent”页，点另一个 agent 进到它的模型列表（`agentopts:<agent>`：core 记着每个 agent 上次报告的配置项；最上面“用它的默认模型”，模型多时有搜索；没在这里跑过的只有默认），选一个就是 `set_agent {thread, agent, model}`（`CMD_SET_AGENT` 的 s2），一步换好。库记下 `EV_AGENT_NEXT`（会话视图的 `agent_next`：`agent`、`model`），输入框的模型按钮这时显示接手的 agent 和模型（强调色），sheet 里自己的 agent 那一行变成可点的“换回来”。草稿里选 agent 后在“模型”页选它的模型（脚注写明）。UI 测试 `testAgentWithModel`（换到 Mock agent 的一个模型，按钮变了，再换回来）。
- **D8 用量（只读）**：设置页（连着电脑时）多一行“用量”：今天 / 本周 / 本月，Token、请求、花费（有价格时）和上一段的对比，下面按模型排（新视图 `usage:<路径>`，路径照 `RK_USAGE` 的写法，电脑上 `core/usage/uquery.c` 汇总的 JSON 原样给出；token 照窗口用 K / M / B）。套餐额度见下面一条。UI 测试 `testUsage`。顺带：测试主机现在带 `YCODE_IMPORT_HOME`（临时目录），不再去读本机真实的 agent 日志做统计（之前测试主机的 `usage.db` 是从真实日志汇总的，已删掉）。

### 计划 17 的 F（2026-12-18）

- **F1 iPad 和横屏**：应用改成 iPhone 和 iPad 都能装（`TARGETED_DEVICE_FAMILY` 1,2，iPad 四个方向都支持，分屏多任务要求）。宽度是 regular 时（iPad、大屏手机横过来、拉宽的窗口）根视图换成两栏（`SplitRoot`，`NavigationSplitView`）：左栏是当前这一页（总控 / 项目 / 设置，底部分段切换），右栏是一个导航栈，会话、草稿、项目页在那里打开（`Nav.open` 在两栏时：会话、草稿、项目从右栏重新开始，从项目页点会话接在它后面，其余页面往后推）；右栏空着时写“没有打开的会话”。宽度在两种之间变时页面跟着搬过去（`Nav.setSplit`）。原来直接改各栈的地方改用 `Nav.back()` / `back(to:)`。UI 测试 `testSplit`（iPad Pro 11 模拟器：`tmp/ui-test-ipad.sh`；手机宽度上跳过）：横过来打开一个会话，列表还在，再竖回去。
- **F2 VoiceOver**：只有图标的按钮都有了说的话（发送、停止、添加附件、权限、更多、分享、复制、移除图片、返回、上下文“已用 N%”），会话行把它的标记读出来（等你、运行中、出错、待验收、置顶、工作树：`accessibilityValue`），改动卡片的文件行读成“路径，加了 N 行，删了 M 行”，agent 的标记旁边有名字所以藏起来。回复下面的复制、分享、翻译点得到的范围改成 44 点（`target()`，图标位置不变），上下文圈和模型按钮 30 点高（和输入框那一排一样）。UI 测试 `testAccessibility`：系统的 `performAccessibilityAudit`（每个控件有描述、点得到的范围）在首页和会话页各跑一次；静态文字的“范围太小”不算（不是可点的），输入框那一排 30 点的按钮放过。动态字体和对比度的审查没跑。

### 计划 17 的 E：发到 TestFlight（2026-12-18）

- **E1 隐私清单**：`apps/ios/YCode/Resources/PrivacyInfo.xcprivacy`：不追踪、不收集数据（显示的东西都来自用户自己配对的电脑）；声明了用到的“需要理由的 API”：UserDefaults（CA92.1，草稿和外观）、文件时间（C617.1，应用自己目录里的显示缓存和目录文件，libuv 的 stat）、开机以来的时间（35F9.1，定时器和连接的测量）。两个 Swift 包（MarkdownView、SwiftTerm）自己的清单由它们带。
- **E2 发布构建**：`xcodebuild -configuration Release -destination generic/platform=iOS` 通过；Swift 里的测试钩子（`YCODE_DIRECT`、`YCODE_OPEN`、`YCODE_BROWSE`、`YCODE_SETTINGS` 这些）都在 `#if DEBUG` 里，发布版的二进制里没有；剩下的 `YCODE_*` 是 C 库的诊断开关（`YCODE_NPF_DEBUG`、`YCODE_TRACE_RES` 等），从环境变量读，手机上没有办法设，留着。清单、iPhone 和 iPad 两种设备都在包里。
- **E3 出口合规**（12-18 用户定）：`ITSAppUsesNonExemptEncryption` 设为 `false`：只用公开的标准算法（Noise、TLS、AES / ChaCha20、X25519、Ed25519，mbedtls 和 Monocypher），保护用户自己设备之间的数据，按豁免申报，不上传出口合规文件。设成 `true` 时 App Store Connect 要 `ITSEncryptionExportComplianceCode`（先传文件、等审出代码），第一次上传就因此被拒。法国上架要另做加密进口申报，正式上架时可以先不选法国。
- **E4 上传**：`apps/ios/ExportOptions-testflight.plist`（app-store-connect，团队 K3A8GL65N8，自动签名）。步骤：先 `tools/build-client.sh ios`；`cd apps/ios && xcodegen generate`；`xcodebuild -project YCode.xcodeproj -scheme YCode -configuration Release -destination generic/platform=iOS -archivePath ../../build-ios/YCode.xcarchive archive`；`xcodebuild -exportArchive -archivePath ../../build-ios/YCode.xcarchive -exportOptionsPlist ExportOptions-testflight.plist -exportPath ../../build-ios/export`；再用 Xcode 的 Organizer 或 `xcrun altool --upload-app`（要 App Store Connect 的 API key）传上去。App Store Connect 里要先建 `best.yai.ycode` 的应用记录；上传和建记录都要账号持有人来做，还没做。
- **iPad 上试出来的（12-18）**：两栏时设置页的“用量”用的是 `NavigationLink`，在 `NavigationSplitView` 的侧栏里它会推进右栏、顶掉右栏的导航栈，之后点会话打不开。设置里的页面（用量、许可）改成路由（`Route.usage`、`.licenses`，两栏时在右栏重新开始，单栏时进设置自己的栈 `Nav.settings`），应用里不再有带目标视图的 `NavigationLink`。电脑卡片和设置里当前电脑那一行写上连接的路径和往返时间（库的 `link` 视图的 `path`：直连、中转（UDP）、中转（WebSocket），`rtt_ms`，没有时用 `ping_ms`），如“已连接 · 直连 · 12 ms”。`testSplit`、`testUsage` 加了这两处。
- **套餐额度（D8 的另一半，12-18）**：设置里“用量”下面一行“套餐额度”，单独一页（`UI/Quota.swift`，`Route.quota`），照窗口“设置 › Agent › 用量”的额度部分：先 CLI 自己的账号（装了的），再各供应商（有 `url` 的），关掉的不列；每个账号一节，标题“名字 · 套餐”，每个窗口一行（名字照 `ui_quota_window_name`，进度条 80% 起橙、95% 起红，右边百分比或“已用 / 总额”，下面“N 小时 M 分钟后重置（时刻）”），余额、到期日，查不到时写原因（key 被拒、不支持、缺凭据、看不懂、过期的旧数据）；还没报告的 CLI 账号合在“还没有报告”一组。右上角和下拉都是“刷新”（新命令 `quota_refresh {agent?}`，`CMD_QUOTA`）。库的新视图 `quota:<档案>`（`RK_QUOTA` 的 JSON 原样）。文案直接用窗口 `settings.ftl` 的 `usage-*`（`gen-mobile-strings.py` 现在也取这些）。没有在模拟器的测试主机上跑 UI 测试：打开这一页 core 会去问测试主机上装着的真 CLI（用的是本机真实的登录），只在用户自己的设备上看；`ycode_client_unit` 测了视图和命令。
- **键盘收不起来（12-18 iPad 上试出来的）**：会话页是翻转的，`scrollDismissesKeyboard(.interactively)` 的下拉方向反了，等于没有办法收起输入框的键盘。改成：滚动对话就收起（`.immediately`），点对话区域也收起（`hideKeyboard()`），输入框获得焦点时键盘上方有“收起键盘”键。终端原来 `ignoresSafeArea(.keyboard)`，键盘盖住了最后几行：去掉后终端随键盘变矮，shell 收到新的行数；终端本身接住所有按键，所以导航栏右边加了一个键盘键，收起 / 弹出。UI 测试 `testKeyboard`（模拟器开着硬件键盘，只看得到键盘上方那一条；终端在屏幕键盘上方的位置要在真机上看）。
- **“收起键盘”键挪进输入框**（2026-12-30）：iOS 26 起键盘自己的工具栏（`ToolbarItemGroup(placement: .keyboard)`）是浮着的一块玻璃，不再把输入框往上顶，正好压在输入框底部那一行上：发送键被遮住一块，“模型”按钮点了没反应（那一条整行都接点击）。现在键在输入框里、文字的右边，有焦点时才在，所有系统一样；键盘上方因此少了一条，iOS 18 上输入框低了约 44 pt。`testKeyboard` 加了断言：键盘在时，会话页和草稿页的添加、模型、发送、收起四个键都在键盘上方、互不重叠、点得到，“模型”点得开（没改时 iOS 26.5 上点不开）。新建的模拟器第一次弹键盘会有一页教学挡着，先 `xcrun simctl spawn <设备> defaults write com.apple.keyboard.preferences DidShowContinuousPathIntroduction -bool true`。
- **切出再回来连不上、连接慢（12-18 真机上查的）**：
  - 原因：手机切到后台后 iOS 把应用挂起，回来时库还以为通道在：“回到前台立即重试”只在通道断了时才做事，于是要等 45 s 没有回音（`NPF_DEAD`）才认定断了；之后的重试沿用挂起前的 UDP 端口和到平台的信令连接，libnpf 自己的 online 标志也可能还是“在线”，只调 `npf_peer_connect_now`，一直连不上，只能杀掉应用。
  - 改成（`client/link_npf.c`）：离开超过 `AWAY_PROBE_S`（3 s）回来时，通道还在就立即 ping，`PROBE_MS`（2.5 s）内没有任何回音就结束这个会话、`npf_network_changed`（重开套接字和信令）、马上再连；通道已经断了且离开超过 `AWAY_RENEW_S`（20 s）也直接重开。应用用 `NWPathMonitor` 看网络（接口变了：Wi‑Fi ↔ 蜂窝、VPN），新命令 `network_changed` 让 libnpf 立即换到新网络，不等它自己的超时。
  - 冷启动的时间（真机，经 ycc.yai.best，同一个局域网）：共 2.6 s：连上平台信令并登录 0.7 s，**测 NAT 1.6 s**（`npf_node_udp_ready`：打洞要的 NAT 类型测出来才发起呼叫），呼叫到中转会话 0.1 s，打洞成功 0.08 s，服务和 hello 0.15 s。原来启动时那次“回到前台立即重试”会在 0.4 s 时重开套接字，把正在连的信令和 NAT 测量作废重来：现在启动后 `START_QUIET_S`（5 s）内、还没连上过时不这样做。NAT 测量的等待用 libnpf 的补丁 0009 去掉了（见下一条）。
  - 测试：`testBackground` 照旧通过（模拟器）；真机上切出再回来、切网络要人拿着手机看。顺带：几个 UI 测试改用 `clear()` 清空输入框（之前留下的草稿会混进要发的消息里）。
- **先中转、后打洞（12-18，libnpf 补丁 0009）**：libnpf 登录后要等第一次 NAT 测量完才发起呼叫（`node_nat_login`），手机上这 1.6 s 就是冷连接的大头。补丁加了一个设置 `login_nat_wait`（默认 1，和上游一样），客户端的连接设成 0（`client/link_npf.c` 的 overrides）：登录后立即经中转呼叫（假定 UDP 可用），测完 NAT 后平台按 `punch_update` 的 "profile" 安排打洞，已经连着的会话再换到直连。真机实测（iPhone 16 Pro，经 ycc.yai.best，和电脑同一个局域网）：会话建立 2.43 s → 0.43 s，能用（core 的 hello）2.58 s → 1.12 s，换到直连 2.64 s（之前 2.50 s）；换路径时首批数据正在传，没有警告、没有断通道。中转上 hello 比通道晚 0.55 s（直连时 0.05 s），原因和改法见下一条。
- **首屏的数据先压缩（12-18，`YC_CAP_EARLY`）**：查下来，hello 晚到不是握手慢：core 给新客户端的第一屏（`yc_greet`：设置、每个项目、每个会话连同摘要、用量、队列、标记，窗口状态）都在 `EV_HELLO` 之前发，而紧凑帧和 zstd 要等 hello 之后才开，所以这一屏是原样发的；用户电脑上 117 个会话，hello 之前收到 86.8 KB、72 次读。经香港中转（往返约 0.1 s），新连接的发送窗口从小开始、每个往返翻倍，75 个数据报要 3–4 个往返。改法：新的能力位 `YC_CAP_EARLY`，客户端在 `CMD_HELLO` 里说它会在 `EV_CAPS` 处切换；认识它的 core 在第一屏之前先发一个原样的 `EV_CAPS`（seq 是选定的能力位，和 hello 的一样），之后的帧（第一屏和 hello）都是紧凑帧加 zstd（`core/clients.c` 的 `deliver` 在 `EV_CAPS` 处切换，`proto/wire.c` 的读取器也是）。老的 core 不认识这一位，照旧；老的客户端不说这一位，也照旧。窗口（`ui/env.c`）发的也是 `YC_CAPS`，经 SSH 的远程窗口一样受益。测试主机实测（模拟器，直连，同样的数据）：hello 之前 35.8 KB → 6.1 KB。用户电脑上那 87 KB 估计到 15 KB 左右，中转上少 2 个往返，约 0.3 s。**要电脑上的 core 也是这一版才有效**：现在电脑上跑的是装好的 `/Applications/YCode.app`。测试：`test_wire_zstd` 加了 `EV_CAPS` 之后压缩的第一屏和 hello、5 字节一读。

## 第 6 步：Android 第一版（2026-12-18）

功能照 iOS（到计划 17 的 A、B、D、F 为止），交互照 Android 的习惯，配色用桌面的两套内置配色（用户 12-18 定）。C 库一行没改：桌面和 iOS 用的视图、命令、终端、附件、密钥回调原样用上。

### 工程

| 在哪 | 做什么 |
|---|---|
| `apps/android/` | Gradle 工程：AGP 9.5.3、Kotlin 2.5.0、Compose BOM 2026.12.00、compileSdk 37.1、targetSdk 36、minSdk 26；`applicationId` 是 `best.yai.ycode`。版本全在 `gradle/libs.versions.toml`，校验和在 `gradle/verification-metadata.xml`（`--write-verification-metadata sha256` 生成，加依赖后重跑） |
| `app/src/main/c/ycc_jni.c` | JNI 桥，纯 C：`best.yai.ycode.client.Native` 的 external 函数一一对到 `ycode_client.h`；字符串一律按 UTF-8 字节数组过（JNI 自己的“modified UTF-8”过不了 U+FFFF 以上的字）；唤醒和两个密钥回调在库的线程上，第一次时 attach 到 VM、线程结束时 detach（pthread key），每次回调在自己的 local frame 里 |
| `app/src/main/c/CMakeLists.txt` | 把 `build-client/out/android/<abi>/libycode_client.a` 链成 `libycode_jni.so`（16 KB 页对齐）；没有这个 `.a` 时报错说先跑 `tools/build-client.sh android` |
| `client/Client.kt` | 对应 iOS 的 `Client.swift`：每个视图键一个 `Doc`（Compose state），`Uses(键…)` 在组合里用、离开时放（键变了先用新的再放旧的）；唤醒后 `Handler.post` 回主线程，两次取之间至少 80 ms |
| `client/Secrets.kt` | 直连密钥：AES-GCM，密钥在 Android Keystore 里（不出 Keystore），密文在 `noBackupFilesDir`；整个应用不进备份和设备迁移（`allowBackup=false`、`data_extraction_rules.xml`） |
| `client/Strings.kt` | 读同一份 `strings.json`（`tools/gen-mobile-strings.py` 现在也写 `apps/android/app/src/main/assets/strings.json`）；系统自己显示的几个字（应用名、快捷方式）在 `res/values*/strings.xml` |
| `ui/Theme.kt` | 配色，见下 |

构建：先 `tools/build-client.sh android`，再在 `apps/android` 里 `gradle :app:assembleDebug`（要 JDK 21：本机用 Homebrew 的 `openjdk@21`，`JAVA_HOME=/opt/homebrew/opt/openjdk@21/libexec/openjdk.jdk/Contents/Home`；JDK 27 编不了 AGP）。仓库里有 Gradle wrapper（9.9.2）。发布构建开 R8，`proguard-rules.pro` 保住 JNI 回调的类；发布版（两个 ABI）约 13 MB。

### 配色

`Theme.kt` 把 `src/ui/look/theme.c` 的两套内置配色（深色 frame `#15171C` / card `#1B1E24` / popup `#23272E`、正文 `#D4D8DF`、强调 `#78AEF2`；浅色 `#E9EBEF` / `#FBFBFC` / `#FFFFFF`、正文 `#24272E`、强调 `#2B66D2`）铺到 Material 3 的颜色角色上（background、surface 各层、onSurface、outline、primary…），关掉 Material You 的壁纸取色。状态色用桌面的（运行蓝、等你琥珀、出错红、待验收用 git 的“新增”绿）；代码的颜色照 `theme.c` 的 `shared[]` 表从 9 个语法色取，和桌面窗口、文件预览一样。界面上只叫“深色”“浅色”“跟随系统”，不出现内置主题的名字。

### 和 iOS 不同的地方（照 Android 的习惯）

| iOS | Android |
|---|---|
| 底部三个标签 | `NavigationBar`；在二级页面里收起；在别的标签的根页按返回回到总控（Material 的规则），再按退出 |
| iPad 两栏 | 宽度 ≥ 600 dp（平板、折叠屏、手机横过来）：`NavigationRail` + 380 dp 的列表栏 + 详情栏（自己的返回栈），规则同 iOS 的 `Nav.open` |
| 返回钮、左滑返回 | 系统返回和预测性返回（`enableOnBackInvokedCallback`），Navigation 3 的 `NavDisplay`，每个目的地一个返回栈（`Nav.kt`） |
| 右上角撰写按钮 | 总控和项目页的 `ExtendedFloatingActionButton`（滚动后收成图标） |
| 下拉出搜索框 | 标题栏的搜索图标，点开后搜索框就在标题栏里，返回关掉 |
| 行左滑：允许 / 拒绝、归档 | `SwipeToDismissBox` 两个方向：等你的会话右滑允许、左滑拒绝；其余右滑稍后处理（再滑放回）、左滑归档（已归档的取消归档） |
| 行长按：上下文菜单 | 长按进入多选（Android 的习惯），顶部换成上下文操作栏：置顶、稍后、归档（全都归档了时是取消归档），只选一个时 ⋮ 里有重命名；返回退出多选 |
| 组、项目的“全部 N 个”在 sheet 里 | 推进一个页面（`Route.Group`、`Route.Project`），有返回 |
| 添加项目是 sheet | 一个页面（`Route.AddProject`），返回沿走过的文件夹退回，再退出页面 |
| ⋯ 菜单 | ⋮ 的 `DropdownMenu` |
| 模型、权限、上下文、切换面板、活动 | `ModalBottomSheet`；活动 sheet 里的返回先退回列表 |
| 确认框、改名 | `AlertDialog`；删除会话的对话框里是开关 |
| 顶部的提示 | `Snackbar`（划走或超时都发 `toast_done`） |
| 对话翻转、收起键盘的按钮 | `LazyColumn(reverseLayout = true)`；滚动就收起键盘，系统返回也收起；`Scaffold` 的内容 inset 用 `safeDrawing`（含键盘），输入框贴着键盘 |
| SwiftTerm | termlib 0.4.0（connectbot，内含 libvterm）：字节从 `ycc_term_read` 喂进去，按键从 `onKeyboardInput` 回去；键盘上方一行 Esc、Tab、Ctrl、Alt、方向键、`| ~ / -`（Ctrl、Alt 点一下管下一个键，点两下锁住） |
| AVFoundation 扫码 | CameraX 的预览和帧 + ZXing 的 QR 读取；进 sheet 时问相机权限，拒绝或没有相机时说明改用粘贴 |
| `PhotosPicker` | 系统的照片选择器（`PickMultipleVisualMedia`，最多 4 张），转成 PNG 交给 `ycc_attach` |
| Quick Actions | App Shortcuts（`res/xml/shortcuts.xml`：最近项目里的新会话） |
| `NWPathMonitor` | `ConnectivityManager` 的默认网络回调，换网络时发 `network_changed`；前后台用 `ProcessLifecycleOwner` 发 `foreground`，离开 30 分钟回到总控 |
| 简单编辑（`UITextView`） | `BasicTextField` + `VisualTransformation` 上色（停顿 0.35 s 后在后台线程算，文字和光标不动） |
| VoiceOver | TalkBack：只有图标的按钮都有描述，会话行的标记在 `stateDescription` 里；点击区 48 dp |

### 调试和测试

- 调试版的启动参数是 intent 的 extra（`adb shell am start -n best.yai.ycode/.MainActivity -e YCODE_DIRECT 10.0.2.2:<端口>:<密钥>`），名字和 iOS 一样：`YCODE_DIRECT`、`YCODE_OPEN`、`YCODE_BROWSE`、`YCODE_SETTINGS`、`YCODE_ENV_DROP`、`YCODE_DUMP`、`YCODE_NOLOOK`、`YCODE_PLAIN`；只在 `BuildConfig.DEBUG` 里读。调试版的 test tag 同时是 resource id（`testTagsAsResourceId`），`uiautomator dump` 和 adb 脚本能按它点（菜单和 sheet 是另一个窗口，里面的要按文字点）。
- 测试主机照 iOS：临时数据目录带 mock agent（`mock`、`mock-claude`、`mock-codex`）、`ycode remote enable --port <端口> --host 127.0.0.1`、`YCODE_IMPORT_HOME` 指向临时目录；模拟器里 `10.0.2.2` 就是本机。
- **注意**：主机上装着真的 CLI 时，草稿默认的 agent 可能是真的 Claude Code，测试一律先在模型 sheet 的 Agent 页选 mock。
- instrumented 测试 `app/src/androidTest/.../FlowTest.kt`（`gradle :app:connectedDebugAndroidTest -Pandroid.testInstrumentationRunnerArguments.YCODE_DIRECT=10.0.2.2:<端口>:<密钥>`；不给主机时跳过）：`draftPermissionAnswer`（草稿 → 选 mock → 发送 → 允许 → 看到回答和改动卡，6.7 s）、`menuPages`（⋮ → 文件 → 预览 README）、`subagent`（mock Claude 的子 agent 行打开活动 sheet 里它的只读对话）。12-18 在 API 35 的 arm64 模拟器上三个都通过。
- 手动在模拟器上看过（截图）：总控（未连接、已连接）、草稿、模型 sheet、审批卡、跑完的一轮（工具组、Markdown、代码着色、改动卡）、展开的工具组、改动和 diff、文件、预览、编辑、终端（主机上的真 shell，重新进入接回原来的输出）、设置（“已连接 · 直连 · 7 ms”）、项目、添加项目、深色、横屏的两栏。发布版（R8）在模拟器上：按地址添加电脑（走了 Keystore）、终端。

### CI 和发布（2026-12-18）

- **`.github/workflows/android.yml`**：master 的推送和 PR，改到应用、`src/`（窗口的 `src/ui/` 不算，但它的 `lang/locales/` 算）、`include/`、`third_party/`、mock agent、根目录的 CMake 或这几个脚本时跑；也能手动跑。`build`：wrapper 校验、JDK 21、装 NDK 28.2 和 `platforms;android-37.1`、生成的文字和许可证是最新的、`tools/build-client.sh android`、`assembleDebug assembleRelease assembleDebugAndroidTest`，APK 和 C 库作为 artifact。`test`：用同一份 C 库，构建 `ycoded` 和 `ycode_wireclient`，开 KVM，`reactivecircus/android-emulator-runner` 起 API 35 的 x86_64 模拟器，跑 `tools/android-test.sh`；报告不管成败都上传，临时主机的 `core.log`（`outputs/mock-host/`）也在里面。
- **`tools/android-test.sh`**：在临时目录起一个只有 mock agent 的无窗口 core（`ycoded remote enable --host 127.0.0.1`，两个 git 项目经 `ycode_wireclient --spawn ycoded --bridge` 加上），拿直连密钥，跑 `connectedDebugAndroidTest`，结束时停掉 core（它的 helper 跟着退出）；`--host-only` 只起主机、打印 `YCODE_DIRECT`。数据目录是 `~/.ycode` 时拒绝。跑完由 `tools/android-results.py` 读 Gradle 写的 XML（跑之前先删掉上一次的）：源码里每个 `@Test` 都要在里面而且通过，主要那一段只有 `projectGroup`、`botsWaiting` 可以跳过，`--bots`、`--group` 只要自己那一个、不许跳过；不对就失败，不管 Gradle 说什么。主机的 `core.log` 留在 `app/build/outputs/mock-host/<main、bots、group>/`，直连密钥先换掉（本来也没有写进去过）；拿不到密钥就不留。本机：`YCODE_BIN_DIR=build GRADLE=gradle tools/android-test.sh`（本机 Java 下载 wrapper 的 TLS 有时被断，用 Homebrew 的 gradle 一样）。
- **12-23 到 12-29 为什么一直红**：两个真的错，都不是测试或模拟器慢。① `ownTools` 找不到 `own-card`：上面“手里的页比索引短”。② `wireclient: the program ended before its line`（`--bots` 那一段每次都这样，第一段偶尔）：Linux 上 bridge 用 `systemd-run` 拉起 core 时，`uv_close` 了一个栈上的 `uv_process_t` 就返回，段错误；`a96d9bd2`（12-25）改写 `yc_core_launch` 时已经没有了。在 Ubuntu 24.04 的容器里用一个假的 `systemd-run` 各跑 40 次：之前 40 次都崩，之后一次没有。`ownTools` 要 25 秒左右，其中 20 秒是报告的节流（`YC_REPORT_THROTTLE`），不是卡住。
- **`ownTools` 等不到 `ask-own`**（2026-12-29，运行 52469336661 第 1 次）：草稿发出去以后，手机把项目里第一个以前没有的会话当成自己的，而列表是最近更新的在前。mock Claude 一开始就派出一个会话，手机慢一点、两个在同一次刷新里到，打开的就是派出去的那个，审批在另一个会话里等着。真用的时候也会这样，不只是测试。会话视图加了 `by`（谁的 agent 发起的，`EV_THREAD` 的 base，0 是人），草稿只认 `by` 是 0 的、其中 id 最小的。测试里发送后把主线程占住 3 秒（`startWith` 的 `stall`），这样每次都走到这条路：没修时必败，截图上开着的就是派出去的那个会话。iOS 的草稿原来是同一种写法，同一天照样改了（`UI/Switch.swift` 的 `DraftView`）：界面测试在另一个进程里，占不住应用的主线程，所以调试版加了启动变量 `YCODE_STALL=<秒>`，草稿发出去后主线程停这么久；`testOwnTools` 用 3 秒，没修时必败（iOS 18.6 和 26.5 的模拟器各试过），开着的也是派出去的那个。
- **`ownTools` 点了 `own-row` 没打开**（2026-12-31，运行 52882647863 第 1 次）：测试的错，应用没有丢点击。折叠的三行展开时，最后一行（发消息的）运行时就显示过，内容已经在手机上；第一行（读会话的）展开以后才去取。所以刚展开时“第一个 `own-row`”是最后那行，它看得见，`performScrollTo` 什么也不做；这时第一行到了，而 `onFirst()` 每一步都重新找，`performClick` 点的就成了还在列表上沿外面的那一行，落在标题栏上。看得见的那行位置一点没动，人去点是点得开的。日志里的证据是点击声（`AS.PlaybackActivityMon: No piid`）：前四下都有，这一下没有。扣住第一行的内容、滚完再放出来就必败（5 次 5 败）。现在 `FlowTest` 里“滚到再点”都用 `tapFirst`：先认定一个节点，滚和点都是它；`ownTools` 还先等两行都到。**写测试时不要在 `onFirst()` 后面分两步做事**。
- **点了 `model` 选择面板没开**（2026-12-31，本机约六遍里一遍，每次不同的测试）：测试的错。新会话页一打开就弹键盘，页面跟着上移，测试在它移动时取到按钮的位置再点，点到的是按钮原来的地方（截图上键盘已经在、面板没开）。现在 `FlowTest` 点 `model` 和 `send` 用 `tapUntil`：点了没有结果，1.5 秒后再点；之后连跑 10 遍都过。`stall` 的那条路仍只点一次。
- **Linux 上主机的 `core.log`**：有用户的 systemd 时 core 由 `systemd-run` 拉起，写的是 journal，数据目录里没有 `core.log`，所以 12-29 加的“留下 `core.log`”在 CI 上一直是空的。`tools/android-test.sh` 设 `YCODE_NO_SYSTEMD_RUN=1`；还是没有时说一声，不再默默跳过。
- **加了模块或依赖以后，用全新的 Gradle 缓存构建一次**（2026-12-31）：依赖校验（`gradle/verification-metadata.xml`）开着，但本机缓存里已有的 POM 不再查，缺了也不报，到 CI 才红（yremote-kit 的模块要的 `kotlinx-coroutines-bom` 1.6.4 就是这样）。做法：`GRADLE_USER_HOME=$(mktemp -d)` 加 `android.yml` 里那条 `./gradlew` 命令和 `--continue`，缺的到 Maven Central 核对校验和再补进去，换一个新的空目录再跑到通过；不关校验。
- **本机跑要用默认的 adb 端口**：设了 `ANDROID_ADB_SERVER_PORT` 时 AGP 的测试进程连不上设备，一个测试都不跑，Gradle 却报 `BUILD SUCCESSFUL`；`tools/android-results.py` 会报失败。
- **`release.yml` 的 `android`**：同一个 tag，签名的 APK 进 Release，app bundle 传到 Play（secret 和变量见 `docs/releasing.md` 的“签名”）。`release` 等它做完。
- **验证**：`actionlint` 过了；在 Ubuntu 24.04 的容器里构建 `ycoded`、用 `tools/android-test.sh --host-only` 起主机，模拟器对着它三个测试都过（Linux 上的主机第一次跑）；`tools/android-test.sh` 在本机从头跑到尾（起主机、三个测试、停主机）。`build` 任务在 Linux 上的 `tools/build-client.sh android` 和 Gradle 构建没在本机复现过（x86_64 的容器镜像拉不下来），要看 GitHub 上第一次跑。签名路径用一把临时密钥在本机试过：`assembleRelease bundleRelease` 出签名的 APK 和 AAB，`apksigner verify` 认得；`verification-metadata.xml` 覆盖到 `bundleRelease` 和 `connectedDebugAndroidTest`。GitHub 上真跑要等推送。

### 第 6 步剩下的

- iOS 的 28 个 UI 测试只移植了 3 个；其余功能（翻译、提问卡片、断线条、没发出的字、归档 / 稍后、“/”和“@”、子 agent 等审批、切后台、添加项目、回到这里、编辑、搜会话、图片和大文件、工作树、换 agent 选模型、用量、额度、平板、TalkBack）代码照 iOS 写了，大多只在模拟器上点过或还没点过，要一项项补测试。额度页会让主机去问装着的真 CLI，照 iOS 不在测试主机上跑。
- 没有真机：扫码、相册附图、换网络、切后台再回来、经平台中转都只在模拟器上或还没走过。
- Play 上架：签名密钥、Play Console 的应用记录和数据安全表、内部测试轨道，都要账号持有人做。
- Play 上架：要先在 Play Console 建 `best.yai.ycode` 的应用、开 Play 应用签名、生成上传密钥并放进 secrets（见 `docs/releasing.md`）。

## YCode 自己的工具（第 25 批第 6 步，2026-12-23）

设计在 `docs/design/agent/own-tools.md` 的 OT12。会话里 YCode 自己的工具（派活、读会话、发消息、工作树、服务器、bot 的）在手机上也说人话；说的是哪个会话，点那一行就进那个会话。

- **数据**：`item:<会话>:<seq>` 多了三样。
  - `row` 换成“怎么说”的几个部件（`client/ownsay.h`，和窗口同一份）：`verb` 是文案 id，`name`（或 `name_id` 加 `name_n`，对象没了时的“会话 12”）和 `n` 放进它里面，`arg` 跟在后面（`arg_name` 为真时后面跟的是名字），`how` 加 `how_n` 是结尾，`ms` 用时（`took_first`：时间写在前面）。**有 `arg_name` 就是自家的工具**，别的工具没有这个字段。
  - `own`：`thread` 是它说的那个会话，`now` 是那个会话现在怎么样（标题、agent、在跑、等你、分支、改了几个文件；已经删了是 null），`card` 为真画成卡片，`threads` 是列出来的会话（`more` 是没带上的个数）。那个会话变了，这一条的文档也重写（`ycc_view_use` 返回的数里算上它），卡片不用另外订阅。
  - `cards`：别的会话发来的消息（报告、任务、追加的指令、进度、提问）拆成卡片，和窗口同一份 `client/msgcard.c`；排着队的消息（`thread:<id>` 的 `queue`）也有。`label`、`how` 是文案 id，`text` 是正文。
- **审批**：`thread:<id>` 的 `ask` 多一个 `own`：`kind`（文案 id）、`about` 是一句话的标题，`rows` 是每个参数一行（`label` 是文案 id，没有就用 `key`，agent 自己的叫法；`text` 加 `var` 是把值放进去的文案；`block` 单独占一块）。`cut` 为真是参数没拿全，界面写明并照原样显示开头。不是自家的工具时 `own` 是 null，照旧显示 `detail`。
- **派去查东西的**（`look_into`，第 26 批）：同一套数据，行、列出来的会话、`look` 卡片的文案都和窗口同一份；审批里一个问题一块，别的参数（`start_at`、`project`）列在问题下面，读不懂的照原样显示。手机应用没有为它改界面，也没有在模拟器上看过。
- **派活那一行不进折叠组**（`rows:` 里带 `handed`）：和窗口一样，派出去的活一直看得见。
- **界面**：`UI/Own.swift`、`ui/Own.kt`。点会话类的行：那个会话就在下面的话退回去，不然压在上面（`Nav.follow`），所以从派出去的会话点“任务”卡片是回到派活的那个，不会越叠越深。点了去别处的行，参数和答复在长按菜单的“详情”里；列出会话的行展开是一个个能点的会话，不再显示给 agent 看的那张表（有没带上的会话时才显示，它们在那里面）。
- **和窗口不同的地方**：服务器、工作树、bot 的行只说，不跳转；连着派了几个活时各画一张卡，不合成一组；派活的审批里不写新工作树的分支名和安装命令（手机没有这两样数据）。
- **测试**：`ycode_client_unit` 的 `test_own`（各种字段、对象没了、会话变了以后重写、排队的卡片）、`fuzz_client`。界面的是 iOS 的 `testOwnTools`、Android 的 `FlowTest#ownTools`：发一句 “phone own tools”，mock Claude 真的派活、读、列、再发一条要批准的消息，查审批里有消息全文、报告卡片、从卡片和行来回跳。主机用 `tools/android-test.sh --host-only`；iOS 的“新会话”类测试要主机里先有一个会话。Android 加 `-e YCODE_SHOTS 1` 把每一步截图存到应用的外部目录。

## 项目组和几个终端（2026-12-24）

以前手机把项目组当一个普通文件夹：文件、改动、终端都只有组自己的那个文件夹，成员的代码看不到；终端每个文件夹只有第 0 个，电脑上开着的别的看不到。两个平台一起改的，界面是 `UI/Groups.swift`、`UI/Terminal.swift`、`UI/Pages.swift` 和 `ui/Groups.kt`、`ui/Terminal.kt`、`ui/Pages.kt`：

- **终端**：标题是菜单，列出这个文件夹里在跑的 shell（`terms:`，电脑窗口开的也在），勾着现在这个，点别的就切过去；下面是新开，项目组里写明开在哪个成员，或组自己的文件夹；最后是关闭这个（电脑上的标签一起去掉）。进来时接上次看的那个，不在了就接第一个在跑的，一个都没有才新开（项目组开在第一个成员里，和窗口一样）。1.5 s 等不到列表（旧版电脑不回）就照以前那样开第 0 个。名字和窗口同一套：成员名或“终端”，编号大于 1 才写。电脑上把它关了，换到别的，没有别的就退回会话。最多 8 个（`YC_TERMS`），满了不能新开。
- **文件**：项目组的文件夹里先列成员，点进去是它自己的文件夹，标题是成员名；下面才是组自己的文件。在成员里“在对话里引用”写成“成员名/路径”，和窗口一样，core 告诉 agent 完整路径。
- **改动**：“工作区”按成员分段，没有改动的不出现，最后是组自己的文件夹；点开的 diff 问的是那个成员。“这一轮”本来就带成员的。
- **项目列表、草稿选项目**：项目组下面写“项目组 · 成员名”，不写路径。
- **没做**：输入框里的“@”和文件页的搜索在项目组里只找组自己的文件夹；在手机上建项目组、改成员；运行配置。
- **测试**：`tools/android-test.sh --group` 起一台有项目组（hello-app、webshop，各改了一个文件）和一个组里的会话的主机，只跑 `projectGroup`；iOS 是 `testProjectGroup`，对着 `--group --host-only` 的主机，加 `TEST_RUNNER_YCODE_GROUP=1`。主机要新起的：留着上次的终端就不会新开。调试版在 `YCODE_OPEN` 时光标不闪，不然 UI 测试每次等它静下来要等满 60 s。

## 远程桌面和文件（清单第 25 项，2026-12-31）

在手机上看、控制连着的那台电脑，和它互传文件。画面、手势、键盘、文件页都是 `third_party/yremote-kit`（YRemote 手机应用拆出来的组件，它的 `docs/interface.md`），引擎是 libyremote；这里只写入口、要凭据、把两边接起来和说明原因的那些界面。

### 怎么连上

```
手机                                                       电脑
 应用  点“远程桌面” → {"op":"desk_open","seq":n,"want":"screen"}
 src/client/desk.c  CMD_DESK_OPEN ─ 会话用的那条连接 ─▶ core：开关、这台手机的权限档 ─▶ desk-agent 发一次性凭据
                    EV_DESK ◀──────────────────────────────┘
 应用  "desk" 视图的 ask 变成 ready → ycc_desk_take(seq)，取走一次
 yremote-kit 的引擎 ═══ 自己的 libnpf 节点和身份，第二条连接（直连，或经平台：打洞或中转） ═══▶ desk-agent
```

- **不用输密码和编号**：凭据由已经配对的那条连接要来，60 s 有效、用一次。取消远程桌面、它断了，会话那条连接都不知道。
- **凭据是秘密**：不进视图、显示缓存、日志；库里最多留 50 s，被取走、被新的替换、换电脑时抹掉。`desk` 视图只说“问到哪一步、为什么不行”。
- **要的权限**：“远程桌面”要 63 + 64（看、操作、剪贴板、声音这些，加文件）；“文件”要 1 + 64，不起画面。64（`YR_PERM_FS`）只在点名要时才给（core 的 `DESK_PERMS_MORE`），桌面窗口不要，所以没变；“只看”的手机最多得到 1。
- **断了**：组件先自己接（同一个会话）；接不上，应用再要一张凭据，接着传没传完的文件。那台电脑的 desk-agent 重启过时，旧会话那边已经没有了，引擎要 105 s 才放弃，所以应用看到“问了 4 s 没回答、之前是通的”就开一个新会话（`Desk.swift`、`Desk.kt` 里的 mute），实测从断开到接回约 6.5 s。
- **锁屏、切走**：切走时画面停，回来接着看；凭据用过了也不影响，断了就重新要。

### 文件

| 在哪 | 做什么 |
|---|---|
| `src/client/desk.{c,h}` | 能不能用（`RK_DESK` 和 hello 的平台、`perms`）、要凭据、留到被取走；`desk` 视图；`ycc_desk_take` |
| `src/core/remote/desk.c` | “文件”（64）和“端口映射”（256，手机不要）的权限点名才给；旧版本的系统服务不认识时去掉再问一次，并在 `RK_DESK` 的 `perms` 里说明 |
| `apps/engine/ident.c` | 引擎在这个应用里的名字（`yr_ident`） |
| `apps/ios/YCode/UI/Desk*.swift`、`apps/android/…/ui/Desk*.kt` | `Desk`：一次访问从头到尾（要凭据、重来、原因和怎么办）；`DeskPage`：整页的画面、底部的按钮、断开；`DeskPanel`：画质、显示器、分辨率、声音、触控、键位这些；`DeskWords`：给组件的字 |
| 首页的电脑卡片、设置里这台电脑的页面 | 两个入口“远程桌面”“文件”；设置里每台电脑多了一页（名字、连接方式、连接和断开、删除） |

文字都在 `mobile.ftl`（`mobile-desk-*`、`ycc-desk-*`）和 core 的 `core-desk-*`。每个打不开的原因配一句怎么办：表在 `Desk.swift` 的 `DeskWhy.helps` 和 `Desk.kt`，加了原因两边都要加。

### 只有一份 libnpf

`tools/build-client.sh` 把 `ycode_client` 和引擎在一个 CMake 工程里编、合成一个静态库（yremote-kit 的 `tools/build-engine.sh`，里面的 `one-copy.sh` 查到重复的符号就停）。库只有一份，节点是两个：会话一个，远程桌面一个，身份目录也分开（`desk/`）。**改了 `src/client/`、`apps/engine/` 或子模块的 C，先跑它再编应用**：应用链接的是它的产物，旧的不会报错。

### 安装包大了多少

| 包（Release，未签名） | 之前（788df83c） | 之后 | 大了 |
|---|---|---|---|
| Android `app-release-unsigned.apk`（arm64-v8a 和 x86_64 都在） | 13,289,448 字节 | 14,831,248 字节 | 1.54 MB（12 %） |
| iOS `YCode.app`（真机 arm64，`du`） | 28,736 KB | 31,840 KB | 3.0 MB（11 %） |

### 测试

- `ycode_client_unit`：要凭据的每一步（没连上、关着、旧版本、只看、超时、断开后再问、取走一次、过期抹掉）；`fuzz_client` 带上 `EV_DESK` 和 `RK_DESK`。
- `tests/desk-check.sh`：真的凭据、有没有 64、只看的得不到、旧服务的回退；`desk-old-service-check.sh`。
- **`tests/phone-desk.sh ios|android`**：在这台机器上起三台电脑（允许的、关着的、只给看的），界面测试（`DeskUITests.swift`、`DeskTest.kt`）从首页点进去，看画面、点、打字、换面板、翻文件夹、建文件夹、传照片上去、下载 200 MB、断一次接着传、中英文和深浅色；最后在电脑那边核对收到的点击和字、只看的那台什么都没收到、文件真的在。画面是测试源，输入只写日志，不动这台电脑，也不要屏幕录制权限。`ONLY`、`SHOTS`、`KEEP` 见脚本开头；`hosts` 只起电脑，自己连着试。这台 Mac 锁着屏时不开始（锁屏时不给看文件，手机上写着“那台电脑锁着屏”），跑的时候用 `caffeinate -d` 不让它因为闲置锁上。安卓的横屏那遍（`YCODE_DESK_WIDE=1`）结束后把设备转正：原有的测试只在竖屏下成立，而安卓的桌面另外记着上一个应用是横是竖，要有应用在前台时转才算数（只转桌面，下一个应用打开又是横的）。
  - 经平台：`YCODE_TEST_PLATFORM=ycc.yai.best`，第一台电脑用编号和配对密码经测试平台连（要联网，每次在测试平台上留下三台测试设备）。2026-12-31 安卓整遍通过，日志里先是中转、随后打洞成直连，两种都有画面。
  - 声音：iOS 的测试默认不放（`YCODE_DESK_SOUND=0`），`testSound` 单独一个。原因：模拟器里正放着声音的应用被测试结束掉，macOS 的 `coreaudiod` 会留下它的“防止休眠”占用，攒到几十条后系统不再给新的，`xcodebuild test` 报 “Failed to prevent system sleep during UI testing” 起不来。用 `caffeinate -s -t 1` 可以查，`sudo killall coreaudiod` 可以清。
  - 横屏：两个系统都用 `YCODE_DESK_WIDE=1`，换设备用 `IOS_DEST`。Android 由每个测试自己转：在外面用 `adb` 锁方向不行，两个测试之间回到桌面时它又成竖屏。
  - 最后还查电脑上的转发进程没有重启过（`docs/remote.md` “转发进程还没接手就断开的设备”）。
- **CI**：`android.yml` 在模拟器里跑它。Linux 上的电脑是用 `-DYCODE_HEADLESS_DESK=ON` 编的 `ycoded`（只给测试用，发布的不带）：没有截屏和编码器，画面那一项跳过，换成“这台电脑没有画面”的说明；凭据、文件、只看、断开重接都是真的。iOS 的在 Mac 上手动跑，CI 里没有。

### 没有做的

端口映射、录像、手机当被控端。**Mac 的声音**：libyremote 还没有采集 Mac 声音的代码（`os/audio_mac.m`），所以连 Mac 时面板里没有“声音”按钮，写一句说明；Windows 有。它做好以后去掉 `DeskPanel` 里的 `quiet` / `s.mac` 判断。SSH 和 Linux 的电脑没有远程桌面，点进去会说明。

## 还没做

- CI 里编 iOS 的产物（Android 的 12-18 已加：`android.yml`）、在模拟器里跑 `clientcheck`。
- “整个会话改了什么”：core 只有按轮（`RK_CHANGES` 的 n）和工作区（n 0）两种；界面上的“这一轮 / 整个会话”先做成“这一轮 / 工作区”，要真的按会话累计时 core 加一种资源。
- 终端的环每个 1 MB 一次分配好；以后改成按需长大。
- 显示缓存（离线时先显示上次的内容）、平台配对的真实走一遍（现在只测了直连）、切后台再回来：第 7 步。

## bot 在等你的东西（第 21 批第 4 步，2026-12-23）

首页电脑卡片下面一组“你的 bot 在等你”，有才出现，桌面 bot 页的“等你”里除了会话的审批以外的都在（审批是会话，照旧在“等你”那一组）：

- **数据**是视图 `bots`：`waiting` 数组（问题和提议在前，然后是连着失败停下的自动化、它想留下的技能，再是要记住的话；最多 60 条），`count` 是总数（底部标签的角标加上它）。每条有 `bot`、`name`、`kind`（`question` / `new` / `change` / `delete` / `stopped` / `skill` / `memory`）、`id`、`title`、`detail`、`at`，问题带 `options`，提议带 `when`、`check`、`changed`。读模型从 `EV_BOT` 只留名字和三个计数（最多 `YCC_BOTS` 64 个），只对有东西等着的 bot 订 `RK_BOT_HOME`。电脑是旧版本时计数都是 0，这一组不出现。技能（第 29 批）在手机上只能说“不要”：同意之前要读全文，全文在电脑上看。
- **时间的说法**：`src/proto/cronsay.c` 把 cron 读成几种形状（每天几点、每几分钟、哪几个小时里），窗口和手机各用自己的字拼；读不成的照原样显示。
- **界面**：`UI/Bots.swift`、`ui/Bots.kt`。先显示 3 条，其余原地展开。点过以后按钮停 4 秒等电脑的消息；没连上时不能点。文字用桌面的 `dialogs.ftl` 里的那几条（`gen-mobile-strings.py` 的 `WINDOW_IDS`）。
- **测试**：`tools/android-test.sh --bots` 起一台有 bot、有五件事等着的主机（`tests/phone_bots.py` 在 core 停着时写进数据库），只跑 `botsWaiting`：选一个选项、同意提议、重新打开自动化、收下记忆、写一句回答，最后核对主机数据库里都答了。iOS 是 `testBotsWaiting`，对着 `--bots --host-only` 的主机，加 `TEST_RUNNER_YCODE_BOTS=1`。12-23 两边都通过（iPhone 模拟器 iOS 26.5，Android API 35）。
- SwiftUI 里给外层容器加 `accessibilityIdentifier` 会盖掉里面按钮的，卡片上就不加。
