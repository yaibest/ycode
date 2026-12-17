# 第 17 批：手机端

[计划总览](README.md) · 设计：[手机端](../design/mobile/mobile.md) · 依赖：[第 9 批](09-remote.md)（远程，主线已做完）

**状态**：2026-12-17 立项。第 1 步（验证）、第 2 步（C 客户端库）、第 3 步（交叉构建）当天做完，记录在 [`docs/mobile.md`](../mobile.md)；全量 `tests/run.sh` 412 项通过。第 4 步（iOS 界面）等 UI 设计定下来再开始。只依赖第 9 批已经做完的部分；第 16 批（打洞）做完后手机端自动受益，两者不互相等。

**已定（2026-12-17，用户定）**：只做客户端；iOS（Swift、SwiftUI）和 Android（Kotlin、Compose）两个原生应用，不用 CUI；放在本仓库的 `apps/`；最低 iOS 17、Android 8；手机默认 FULL 档；核心是会话和项目，查看文件、终端、编辑排在后面；优先用成熟的库。

## 目标

在手机上看所有项目和会话、新建会话、发消息、答审批、停止，和在电脑前一样及时。断网、切后台、换网络后回来能马上看到旧内容并自己同步。平台和网络上的人读不到内容。

## 范围和顺序

| 步 | 内容 | 前置 | 做到什么算完 |
|---|---|---|---|
| 0 文档和规则 | 设计、这份计划；CLAUDE.md 的语言例外、目录和分层；取消“移动端不做” | — | 本次提交 |
| 1 验证 | 不动现有代码：只编 libuv、libnpf（带本仓库的补丁）、proto，写一个几十行的 C 测试程序，在 iOS 模拟器和 Android 模拟器上经直连连本机的 `ycoded`（mock agent），收到 `EV_HELLO`、列出项目；切后台再回来看能不能恢复；记下体积 | — | 两个模拟器都连通。不通就停下来重新评估 |
| 2 C 客户端库 | 新建 `src/client/`：先只搬不改行为（`link_npf.c`、`res.c`，`link.c` 能在没有家时用），跑全量；再把环境目录的格式、`EV_SUMMARY` 和项目摘要的解析抽成 proto 的纯函数，桌面改用；然后新写没有家的存储、P0 的读模型、按条目分的视图快照、命令 JSON、`include/ycode_client.h` | 1 | 单元测试和 fuzz target；不带界面的 C 测试对着 mock 主机走完 P0（配对、列项目、新会话、流式、审批、停止）；桌面全量不回归 |
| 3 交叉构建 | 第 1 步的构建做成正式的：CMake 出 iOS 的 xcframework（真机 arm64、模拟器 arm64）和 Android NDK 的 `.so`（arm64-v8a、x86_64）；CI 加这两个目标；`tools/check-cross.sh` 加检查 | 2 | 两个平台都能链接，体积记下来 |
| 4 iOS 最小版 | `apps/ios`：配对（扫码、粘贴、深链接）、环境、项目、会话列表、对话、审批、新会话、发消息和图片；文案生成；骨架和淡入；许可证清单 | 3 | 模拟器连本机的 `ycoded`（mock agent）走完 P0；小屏和大屏、深浅色、上百个会话的截图 |
| 5 Android 最小版 | `apps/android`：同第 4 步的范围；JNI 桥 | 3（可以和 4 同时做） | 模拟器上同第 4 步 |
| 6 P1 | 这一轮改了什么（只读 diff）；文件树和只读预览、Markdown 预览、图片 | 4、5 | 两个平台都有自测 |
| 7 真机和后台 | 经平台中转和直连、Wi‑Fi 和蜂窝切换、切后台再回来；显示缓存；TestFlight 和 Android 的测试包 | 4、5 | 真机上跑完 P0，记下首屏时间和往返 |
| 8 P2 | 终端（iOS 用 SwiftTerm，Android 用 ConnectBot 的 termlib，退路是 libghostty-vt）；改小文件并保存（Runestone、KodeEditor） | 6 | 自测 |
| 9 推送 | 平台仓库对接 APNs 和 FCM（或 UnifiedPush），只发“有会话在等你”；手机上的开关；Live Activity 放这一步之后再定 | 7；Apple 开发者账号、Firebase 项目由用户提供 | 真机收到推送，点开直接进那个会话 |
| 10 上架 | App Store 和 Google Play（或先只发 APK）；隐私说明、出口合规；发版手册加手机端 | 7 | 按 `docs/release-runbook.md` 的方式写进去 |

第 4 步（iOS）做完，手机就能用来看会话、答审批，可以停在那里用一段时间。

## 开工时先验证的

评估见设计的[“评估”](../design/mobile/mobile.md#评估2026-12-17第-1-步之前对着代码核的)。

- **第 1 步就是验证**：libnpf 加本仓库的补丁 0001–0005 在 iOS 和 Android 上编译和握手；mbedTLS 的熵源；iOS 切后台再回来时 libnpf 的线程和 UDP 套接字。
- **第 2 步**：`proto/link.c` 没有家时要改什么；桌面 UI 里直接调 `ui/res.c`、`ui/link_npf.c` 的地方，搬过去以后 include 路径和层的检查（`tools/check-deps.sh`）怎么改。
- **第 4、5 步之前**：设计里候选库的 LICENSE 文件逐个核实（已核实的记在设计里），换掉不合规的。

## 不在这一批

- iPad 专门的布局、小组件、手表。
- Git 视图、bot、角色、用量统计、运行配置。
- 手机当主机（手机上跑 core 或 agent）。
