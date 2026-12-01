# 第 7 批：其余功能和平台

[计划总览](README.md) · 前置：第 3 批之后任何空隙都可以做

这一批不是一个连续的阶段，是三条可以分别推进的线。每次只开一条里的一两项。

## 线 A：功能

按“使用者最先碰到”排。设计：[feature-gaps](../design/product/feature-gaps.md)。

| 序 | 条目 | 内容 | 前置 |
|---|---|---|---|
| 1 | F4 | 快捷键改键 | |
| 2 | F5、F6 | 后台任务的输出和停止；ACP 接 MCP 服务 | |
| 3 | F7 | 冲突解决、log | lint 第 1 步 |
| 4 | F8 | diff 批注保存、行内、已解决 | |
| 5 | F9、F11、F12 | 导出会话；额度警示和通知开关；发送前缩小图片 | |
| 6 | F10、F14 | 行内和网络图片；CSV 表格 | F10 要改 CUI |
| 7 | S6 | 自定义主题：`fuzz_theme` → `RK_THEMES` → 设置里选 → 改文件即生效（[设计](../design/product/custom-themes.md)） | `fuzz_theme` 可以随时先补 |

## 线 B：收尾

| 条目 | 内容 | 设计 |
|---|---|---|
| 工作树第 6 步 | `worktree.setup`、存储页、自动清理 | [worktree](../design/worktree/bring-back-ui.md) |
| lint 第 4、5 步 | 配置文件规则、重复定义、提示级；相对 import、Markdown 链接；文件内重命名、词补全 | [lint](../design/editor/lint.md) |
| U19 | 图片预览用 `RK_IMAGE`；剪贴板转码离开 UI 线程 | [ui-frame](../design/performance/ui-frame.md) |
| C7 | 大的 SQLite 删除分块 | [loop-deadlines](../design/stability/loop-deadlines.md) |
| D4、D5、S2、S5 | README；ADE 设计的进度说明；重复代码；长函数 | [docs-structure](../design/product/docs-structure.md) |
| 前几批“有空就做”里剩下的 | | |

## 线 C：平台

设计：[platform](../design/product/platform.md)。**实机先只跑 Windows，机器是 `ssh 102windev`**（2026-11-30 定）。

| 序 | 内容 |
|---|---|
| 1 | Windows 起步：探明 102windev 上的工具链 → 构建 → `ycode_unit`（已做 12-01：MSVC 构建、`ycode_unit` 全过，见 docs/platform.md） |
| 2 | L4、L5、C2 的 Windows 部分（agent 起得来、终端不卡）（已做 12-02：L4 `.cmd` 垫片、L5 恢复前进 Job、C2 原来就有；没有装 agent CLI，真实 agent 在 Windows 上还没跑过） |
| 3 | 自测在 102windev 上跑起来（ssh 会话里建不了窗口时换计划任务或桌面会话），按结果修（跑起来了 12-01：经 ssh 就行，第一次全量 203 过 56 不过；12-02 修到 255 过 4 不过、5 项跳过，剩下的 4 项只在 6 组并行时失败，记在 docs/testing.md） |
| 4 | `os/wss_win.c`（WinHTTP，飞书用；[设计](../design/bot/channel-interface.md)），跑一遍 `os/wss` 的一致性用例。L6 加 Windows 的托盘和登录时启动（[设计](../design/product/tray-resident.md)；要第 6 批第 2 步先在 macOS 做完）（托盘已做 12-02；`wss_win.c` 跟着第 6 批第 4 步飞书，那一批第 3 步起按计划推后；通知的气泡没做） |
| 5 | macOS：菜单栏、检查更新（菜单栏已做 12-02；检查更新要先定从哪里查新版本，等用户） |
| 6 | Linux：L1、打包时 strip 随手做；L2、L3 的其余部分、`os/wss_linux.c`（vendored libwebsockets 加 Mbed TLS）等有 Linux 实机 |

## 完成标准

每一项各自：有自测或单元测试，实现说明进 `docs/`，design 里标“已做”。平台线另外要求：Windows 上全量自测跑过一次，结果（含失败）和“怎么经 ssh 跑自测”记进 `docs/testing.md`。

## 不做

- F13（文字整形）。
- PDF、Office 的内嵌预览；stash 界面。
- 自动更新的静默替换（只做“检查并提示下载”）。
- Intel Mac（不支持）。
- Linux 实机运行和 Linux 的托盘。
- 没有实跑验证时不提前零散地改平台代码（A2、C2、T7 除外，它们在第 1 批）。
