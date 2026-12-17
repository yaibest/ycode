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
