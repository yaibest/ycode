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

## 还没做

- CI 里编 iOS 和 Android 的产物、在模拟器里跑 `clientcheck`。
- 附图片（`CMD_ATTACH_IMAGE` 带 PNG 的 blob）：命令是 JSON，不适合放大块二进制，要单独加一个 `ycc_attach` 之类的接口。
- 添加项目时浏览主机的文件夹（`RK_BROWSE`）、agent 的选项（`RK_AGENTOPTS`）、`@` 文件（`RK_FILEINDEX`）的视图：P0 的界面要用，第 4 步做界面时一起加。
- 显示缓存（离线时先显示上次的内容）、平台配对的真实走一遍（现在只测了直连）、切后台再回来：第 7 步。
