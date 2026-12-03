# 已知问题和剩余缺口

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 已知问题

**已知问题（已记录，待修；设计和顺序见 `research/ycode-root与会话草稿设计.html`）**
- `cui_tests` 的 6 条下拉选择失败（见上面“构建与测试”）。

## 剩余缺口

| 剩余缺口 | 计划 |
|---|---|
| GLFW 的输入法仍在输入法自己的窗口里组字 | GLFW 没有相应 API，不做 |
| 希伯来文、阿拉伯文、泰文、天城文等需要整形的文字显示不对 | 字形都有了，缺的是 CUI 的整形（bidi、组合符号定位）；`CUI_TEXT_SHAPING` 是实验性的，还没在 ycode 里打开 |
| PDF、Office 无法预览 | 用“用系统应用打开”兜底 |
| Windows 只在 102windev 一台机器上跑过（2026-12-02 全量 258 通过 / 1 失败 / 6 跳过，剩下两项偶发，见 `docs/testing.md`）；Linux 只在 arm64 的 Xvfb 里跑过第一个自测场景，另外能在 Docker（AlmaLinux 8）里构建、跑单元测试并打出 x64 和 arm64 的包 | Windows 的偶发项待查；npm 的 `.cmd` 垫片已能解析后直接启动（L4，`base/cmdshim.c`，见 `docs/platform.md`） |
