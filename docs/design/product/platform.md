# 平台（L）

[设计总览](../README.md) · 计划：[第 7 批](../../plans/07-features-platform.md)

## 决定（2026-11-30）

- **实机先只跑 Windows**，机器是 `ssh 102windev`（本机 `~/.ssh/config` 里的别名）。
- **Linux 实机推后**：只保留“打包镜像里跑 `ycode_unit`”（T7）和交叉语法检查；L2、L3 等到有 Linux 实机时再做。
- **不支持 Intel Mac**：macOS 只出 arm64，不为 libghostty-vt 构建 macos-x64，不做通用二进制。

## 现状

- **Windows**：没有实际运行过，只做过交叉语法检查。`third_party/libghostty-vt/lib/windows-x64` 已有；有打包脚本 `tools/package-windows.ps1`。
- **Linux**：2026-11-29 第一次打出 arm64 的 `.deb` 和 `.rpm`，只在 arm64 的 Xvfb 里跑过第一个自测场景。有 A2（`cwd` 被忽略）这个发包前必须修的问题。
- **macOS**：arm64，主力平台。

**在 Windows 真正跑起来之前，下面的 Windows 条目都只是读码看到的；第一次实机运行一定还会有别的。** 所以先让它跑起来，再按跑出来的结果修，不提前零散地改。

## Windows 实跑怎么起步

都经 `ssh 102windev`。下面每一步的结果都还不知道，按顺序探：

1. **机器上有什么**：Windows 版本（最低 10）、MSVC 或 clang、CMake、git、Node 和 npm 装的 agent CLI（L4 要用）。缺的记下来，由用户装；ycode 不替机器装工具链。
2. **能不能构建**：把仓库同步过去（git 或 rsync），照 `tools/package-windows.ps1` 的构建参数配一个 Debug 构建。交叉语法检查查不到的链接错误在这里第一次出现。
3. **`ycode_unit`**：不需要窗口，ssh 会话里就能跑。这是 Windows 代码第一次真正执行（`os/*_win.c`、ConPTY、路径和编码）。
4. **自测**：窗口是隐藏的，但 ssh 会话在非交互的窗口站里，建窗口和 GPU 上下文很可能不行。先试；不行就用计划任务或已登录的桌面会话来启动，输出和截图写到文件再经 ssh 取回。**这一步怎么做要试过才知道**，试出来的办法写进 `docs/testing.md`。
5. 全量自测跑过一次后，把失败列成清单并入下面的条目。

测试仍然不碰用户的东西：`YCODE_DATA_DIR`、`YCODE_TRASH_DIR` 指向那台机器上的临时目录，用 mock agent。

## 条目

| 编号 | 问题 | 做法 | 级 | 量 | 状态 |
|---|---|---|---|---|---|
| L4 | Windows：`env.c:188` 不解析 `.cmd`，npm 装的 CLI 找不到 | 读 `.cmd` 垫片找到 `node.exe` 和脚本路径，直接启动 node；解析不出来的 `.cmd` 不启动并说明原因（BatBadBut，做法在 `docs/platform.md`） | P1 | 中 | 已做（12-02：`base/cmdshim.c`、`os/env.c` 的 `yb_env_command`；102windev 上没装 agent CLI，实机只验证了垫片的解析和启动参数） |
| L5 | Windows：agent 经 `uv_spawn` 启动后才放进 Job（`acp.c:149`），不是规定的 `STARTUPINFOEX` 加句柄列表 | agent 的启动换成 `os/proc_win.c` 里自己的 `CreateProcessW`（挂起创建 → 放进 Job → 恢复），管道交给 libuv 读写 | P1 | 中 | 已做（12-02，换了做法：libuv 本来就挂起创建 detached 的进程，给它加了 `uv_win_spawn_job`，在恢复前放进 agent 自己的 Job；见 `docs/structure.md`） |
| L6 | Windows：通知、任务栏徽标是空的；逐字符找字体是固定表 | 通知先用 `Shell_NotifyIcon` 的气泡（WinRT toast 需要 C++ 或 COM 的 C 接口）。**和托盘是同一个图标，一起做**（[`tray-resident.md`](tray-resident.md)）。字体实机跑起来后再看 | P2 | 中 | 实跑之后 |
| L7 | macOS：没有自动更新；菜单栏只有 CUI 的最小菜单 | 更新：先做“检查新版本并提示下载”，不做静默替换。菜单栏：把命令面板的命令表按组挂到 NSMenu（快捷键表已有）。~~Intel 的 libghostty-vt~~：不做 | P2 | 中 | 菜单栏已做（12-02，docs/ui.md）；检查更新等定下发布地址 |
| L1 | Linux：`wake_x11.c:26` 在锁外对共享的 Display 调 `XInternAtom` | atom 在初始化时取一次存起来 | P1 | 小 | 不用做了（12-28）：`wake_x11.c` 去掉了，唤醒走 CUI 的 `cui_app_wake` |
| L2 | Linux：非 X11 的构建没有跨线程唤醒，UI 靠轮询 | 用 eventfd（或管道）唤醒，CUI 的事件循环等它 | P2 | 中 | 已做（12-28）：上游 CUI 自己有（`cui_app_wake`），轮询去掉了；没有在真的 Wayland 桌面上跑过 |
| — | Linux：没有 `os/wss`，飞书用不了 | vendored libwebsockets 加 Mbed TLS，`wss_linux.c`（[设计](../bot/channel-interface.md)） | P2 | 中 | 推后到有 Linux 实机 |
| L3 | Linux：废纸篓不接受别的磁盘上的文件（`trash_posix.c:71`）；没有通知；目录监视非递归加 10 秒轮询；二进制 16 MB 没有 strip | 废纸篓按 XDG 规范用那个挂载点的 `.Trash-$uid`；通知先用 `notify-send`；打包时 strip | P2 | 中 | strip 现在就可以做；其余推后 |

## 别的条目里和 Windows 有关的

在 102windev 上一并验证：

| 条目 | Windows 部分 |
|---|---|
| C2 | PTY 输入单独一个线程（已做：`pty_win.c` 的 writer 线程） |
| 工作树 | 路径短（`t<会话号>`）、`-c core.longpaths=true`、删除前必须先停掉里面的进程、删除失败按“被占用”重试 |
| 工作树的 `.worktreeinclude` | `os/` 的 `copy` 在 Windows 上是普通复制 |
| 托盘和登录时启动 | `Shell_NotifyIcon`、`HKCU\…\Run` |
| 飞书的长连接 | `os/wss_win.c`（WinHTTP 的 WebSocket），见 [`bot/channel-interface.md`](../bot/channel-interface.md) |
| A2 | 只影响非 Apple 的 POSIX，Windows 不涉及 |

## 顺序

1. 上面“怎么起步”的第 1–3 步：构建和 `ycode_unit`。
2. L4、L5、C2 的 Windows 部分（没有它们 agent 起不来、终端会卡）。
3. 自测跑起来，按结果修。
4. L6 加 Windows 的托盘和登录时启动。
5. macOS：菜单栏、检查更新。
6. Linux：T7 已在第 1 批；L1 和 strip 随手做；其余等实机。

改到 Windows 或 Linux 代码后在本机先跑 `tools/check-cross.sh`，再同步到 102windev。

## 没验证的

- 102windev 上的工具链和 Windows 版本。
- 隐藏窗口的自测能不能在 ssh 会话里跑。
- 那台机器上有没有可用的 GPU 驱动（没有时 `CUI_RENDERER=software` 能不能跑完自测）。
