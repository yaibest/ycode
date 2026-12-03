# 已知问题和剩余缺口

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 已知问题

**已知问题（已记录，待修；设计和顺序见 `research/ycode-root与会话草稿设计.html`）**
- `cui_tests` 的 6 条下拉选择失败（见上面“构建与测试”）。

**悬空指针和地址复用排查（2026-12-03）留下的，未修**（会崩的已经修了，见 git 记录；这里是错显示、只在没跑过的平台上、或只是隐患的）
- 托盘菜单打开期间被重建（15 s 的刷新或 core 的事件）：菜单项的 id 是行号，“等你”的会话按 `tray.c` 的 `menu_threads[k]` 找，重建后可能打开另一个会话（macOS、Windows 都是；`os/tray_win.c` 的 `TrackPopupMenuEx`）。修法：菜单项里直接带会话 id，或打开期间不重建。
- 分屏时折叠块的“…”小块的点击区：`paint_editor` 在 `cui_end_frame` 里才跑，写的是当时的 `ed`（焦点窗格）的 `D.chip_hit`，各窗格互相覆盖。不崩，只是点不中。
- `os/pty_win.c` 的 `finish`：读写线程等 2 s 不结束也照样释放 `p`，之后线程碰到就是释放后使用（Windows 没跑过；读线程几乎不会）。
- `ui/link_socket.c` 的“结束它”按 `core.pid` 直接 SIGKILL，不确认还是不是我们的 core（只在连接卡住时出现，core 几乎一定还活着）。
- core：`sched.c` 的取消循环里先存 `next` 再 `drop` 当前任务，`drop` 会同步调 after 回调；如果哪个回调重新排队或取消了 `next` 就是释放后使用。现在没有这样的回调，加回调时注意。
- core：断开的客户端的编号会给下一个连上的，排队中的结果可能发给新客户端；项目 id 是没有 AUTOINCREMENT 的 rowid，删掉最大的那个后会被复用（线程 id 有防护，项目没有）。都是错结果，不崩。

## 剩余缺口

| 剩余缺口 | 计划 |
|---|---|
| GLFW 的输入法仍在输入法自己的窗口里组字 | GLFW 没有相应 API，不做 |
| 希伯来文、阿拉伯文、泰文、天城文等需要整形的文字显示不对 | 字形都有了，缺的是 CUI 的整形（bidi、组合符号定位）；`CUI_TEXT_SHAPING` 是实验性的，还没在 ycode 里打开 |
| PDF、Office 无法预览 | 用“用系统应用打开”兜底 |
| Windows 只在 102windev 一台机器上跑过（2026-12-02 全量 258 通过 / 1 失败 / 6 跳过，剩下两项偶发，见 `docs/testing.md`）；Linux 只在 arm64 的 Xvfb 里跑过第一个自测场景，另外能在 Docker（AlmaLinux 8）里构建、跑单元测试并打出 x64 和 arm64 的包 | Windows 的偶发项待查；npm 的 `.cmd` 垫片已能解析后直接启动（L4，`base/cmdshim.c`，见 `docs/platform.md`） |
