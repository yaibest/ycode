# 第 11 批：桌面常驻（托盘与 core 同进程，窗口独立）

[计划总览](README.md) · 设计：[托盘和常驻](../design/product/tray-resident.md)（第 0 步重写） · 前置：第 6 批第 2 步（托盘、登录时启动）；与第 9 批第 0 步共用 `clients.c`

**状态**：第 0–7、9、10 步做完（2026-12-04）；第 8 步只做了退路（Linux 没有托盘时窗口用进程内 core、关窗口即全退），StatusNotifierItem 没做（见 `docs/known-issues.md`）。合并进程实测 13.7 MB footprint（不比 16.6 MB 差）。

**已定（用户，12-04）**

- 桌面应用是常态：点 app → core、托盘、窗口三件套齐全；托盘常驻，用来管理 core 和窗口。
- 拓扑：常驻进程 = core + 托盘（同一个进程，主线程跑托盘，core 在自己的线程和自己的 libuv loop 上）；窗口是独立进程，仍走现在的套接字帧路径。
- 本地单窗口；多客户端留给以后的远程客户端。
- Linux：有托盘（StatusNotifierItem，GNOME、KDE）就上托盘；没有托盘则窗口退出即全部退出（窗口进程自带 core）。
- ⌘Q = 完全退出（core、托盘、窗口）；关窗口 = 只关窗口。
- 托盘图标沿用 `packaging/icons/tray/*.rgba`，不换字形。

## 为什么是这个拓扑（12-04 量过的）

| 量到的 | RSS | footprint |
|---|---|---|
| core 单独（空数据目录） | 12.8 MB | 4.5 MB |
| core（socket 模式，4 个 agent 流式 + 真实数据） | 14.7 MB | 5.8 MB |
| 托盘（`YCODE_TRAY_TEST`，无图标） | 10.1 MB | 2.5 MB |
| 托盘（真实菜单栏图标） | 45.8 MB | 12.4 MB |
| 窗口（`busy`，4 个 agent 流式，隐藏窗口） | 中位 97.2 MB | 中位 118.8、峰值 196.0 MB |
| 窗口 + 进程内 core（`bench.sh memory`，空闲） | — | 37.4 MB |

序列化（进程内 + `YCODE_WIRE=1`，只算编解码）：4 agent 流式帧 p95 0.13 → 0.24 ms；1 万条会话打开 38 → 40 ms、滚动 p95 0.43 → 0.81 ms；4 万行终端帧 p95 0.09 → 0.17 ms。

- 走内存只省 0.1–0.4 ms/帧，不值得拿“UI 崩了 core 一起死”去换 → 不做“窗口与 core 同进程”。
- core 常驻 4–6 MB footprint，“有 bot 才常驻”这条例外规则可以取消；600 s 空闲退出只留给无托盘、无头。
- 托盘带上菜单栏图标后 footprint 12.4 MB，比 core 大；分开两个进程合计 16.6 MB footprint、58.4 MB RSS。并进 core 进程省一份基础库、一个进程和一条 IPC，合并后的数字实现后再量。
- 窗口 37 MB（空闲）到 119 MB 中位、196 MB 峰值（4 个 agent 流式）：窗口进程不能当常驻进程。
- 完整表格在 `docs/testing.md`“常驻进程的内存”；测量脚本不在版本管理里，macOS 沙箱禁止 `bind` 套接字，要在普通终端跑。

## 目标

“UI 挂了 core 没挂”从看不见变成看得见、能恢复；“用户以为退了其实后台还在”消失；常驻成本有数字兜底。

## 范围和顺序

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 涉及 |
|---|---|---|
| 0 | 重写设计：`tray-resident.md` 的进程模型、“什么时候有托盘”表、退出语义、菜单（加“后台状态”行和“窗口异常退出”行）、“没验证的” | 文档 |
| 1 | 常驻进程入口：主线程跑 `yc_tray_run`、core 跑子线程（`inproc_start` 已是这个结构）；无托盘平台退化成现在的纯 `ycode --core`；窗口拉起的是带托盘的常驻进程 | `src/core/core.c`、`third_party/ybase/src/os/daemon_posix.c`、`third_party/ybase/src/os/daemon_win.c`、`src/ui/tray/tray.c` |
| 2 | `clients.c` 支持“1 个进程内客户端（托盘）+ N 个套接字客户端”：进程内客户端固定一个 id、`yc_clients_listen` 不再清空 `connected`、路由同时投进程内队列和连接；托盘改用进程内 link | `src/core/clients.c`、`src/proto/route.c`、`src/ui/tray/tray.c` |
| 3 | 托盘常驻 + 状态行：去掉 `should_go()` 的自行退出；菜单加一行不可点的“后台：N 个会话在跑 / 空闲”；托盘在线时 core 不走 600 s 退出（`YC_CORE_LINGER` 只留给无托盘、无头） | `src/ui/tray/tray.c`、`src/core/core.c` |
| 4 | 启动语义：点 app → 连常驻进程，没有就拉起；第二个实例连上后请求“前置已有窗口”，由 core 按 id 转给窗口客户端；`ui_tray_ensure` 退役 | `src/ui/main.c`、`src/ui/views/bots.c`、`src/core/clients.c`、`src/proto/msg.h` |
| 5 | 退出语义：关窗口、⌘W 只关窗口；⌘Q = 完全退出（有任务先确认）；窗口退出前发告别帧 | `src/ui/main.c`、`src/ui/actions.c`、`src/ui/views/picker.c`、`src/proto/msg.h` |
| 6 | 崩溃可见可恢复：core 发现“没说再见”的断开且 `busy()` → 给其它客户端发事件；托盘图标变警告、菜单出“窗口异常退出，后台仍在跑 N 个任务”、系统通知、“重新打开”；自动重开最多一次 | `src/core/clients.c`、`src/proto/msg.h`、`src/proto/route.c`、`src/ui/tray/tray.c`、`src/ui/lang/locales/*/tray.ftl` |
| 7 | 窗口无响应：core 按客户端记 ping 超时（link 每 5 s 发 `CMD_PING`，core 现在不判）→ 托盘显示“窗口无响应”并给“重启窗口” | `src/core/clients.c`、`src/ui/link_socket.c`、`src/ui/tray/tray.c` |
| 8（只做了退路） | Linux：`third_party/ybase/src/os/tray_sni.c`（StatusNotifierItem，D-Bus）；探测不到托盘就退回窗口自带 core，窗口退出即全部退出 | 新文件、`third_party/ybase/src/os/tray_other.c`、`src/ui/main.c` |
| 9 | 设置项：“通用 > 在菜单栏显示”（默认开；关掉时写明后台仍在运行）；登录时启动仍默认关 | `src/ui/views/settingsview.c`、`src/ui/lang/locales/*/settings.ftl` |
| 10 | 测试和文档：TRAY 自测扩展、`tests/run.sh` 场景、`docs/core.md`、`docs/ui.md`、`docs/testing.md` | 测试、文档 |

## 完成标准

- 点一次 app：菜单栏有图标、窗口打开、core 在跑；关窗口后图标还在，后台任务继续。
- `kill -9` 窗口进程：托盘图标变警告，菜单出现“窗口异常退出”，点“重新打开”能开窗并接上会话。
- ⌘Q：窗口、托盘、core 全部退出（`run/core.pid` 的进程不在）。
- 第二个实例：前置已有窗口，不开第二个。
- 自测：TRAY（菜单文本）扩到新行；新增异常断开、⌘Q 完全退出、单实例三个场景，登记进 `tests/run.sh`；socket 组里“进程内托盘 + 一个窗口”并存跑通。
- 数字：分开进程的基线已在 `docs/testing.md`；第 1、2 步做完后量合并进程（托盘 + core）的 footprint，不比 16.6 MB 差。`bench.sh` 默认项不退步。
- 全量 `tests/run.sh`、`tools/fuzz.sh replay`（改了 `clients.c` 和协议）。

## 不做

- 不做“窗口与 core 同进程”：UI 崩溃会带走 agent、终端和 bot；远程（第 9 批）要帧路径，本地走内存会让那条路没有本地用户。
- 不让 core 拉托盘、不让 core 发通知：core 不碰 UI、远程就绪；通知由托盘或窗口发（`third_party/ybase/src/os/notify.h` 要求 UI 线程，macOS 还要 app bundle）。
- 不做多窗口：本地单窗口，多客户端留给远程。
- 不换托盘图标。
- 自动重开窗口最多一次，避免崩溃循环。
- 远程相关的（每客户端积压预算、慢客户端、机器 id、版本范围）留给第 9 批；本批只保证 `clients.c` 的改动与它共用。

## 开工时先验证的

- 第 1 步：托盘在主线程、core 在子线程时，core 里“必须在 loop 线程”的假设（`yb_on_loop_thread`）仍成立；`yc_tray_run` 返回后 core 线程能干净结束。
- 第 2 步：进程内托盘 + 套接字窗口并存时，`yc_route` 的 `to` 与受众表、每客户端资源版本（`yc_res_client_gone`）、终端 detach / reattach 都对；先照 `tests/run.sh` 里“two windows”的场景加一个套接字客户端，再加进程内的第三个。
- 第 6 步：托盘进程发系统通知在 macOS 上是否需要 bundle 或授权；不行就只留菜单行。
- 第 8 步：GNOME、KDE 的 StatusNotifierItem 在 Wayland 和无头下的可用性；探测失败必须退回“窗口退出即全退”。
- 内存：分开进程的基线已量（`docs/testing.md`）；第 1、2 步做完后量合并进程的 footprint，确认没有比 16.6 MB 更差，再把“默认常驻”写进文档的预算。
