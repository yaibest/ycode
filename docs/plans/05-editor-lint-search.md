# 第 5 批：编辑器分析、静态分析、全文搜索

[计划总览](README.md) · 前置：[第 3 批](03-large-repo-performance.md)（基准 `type-src`）· 和[第 4 批](04-agent-worktree.md)可以对调

## 目标

- 编辑器的整篇操作离开 UI 线程。
- 不用 LSP 也能回答“这一轮改完有没有明显的错”，并一键交回给 agent。
- 能按内容找到会话和对话里的话。

## 范围

| 条目 | 内容 | 设计 |
|---|---|---|
| S1 | 拆 `editor.c`，缓存收进 `ed_doc` | [analysis-thread](../design/editor/analysis-thread.md) |
| U12 | 文档分析线程：折叠块、符号、查找、备份 | 同上 |
| lint 第 1 步 | 三条确定规则加 JSON；零误报门槛；波浪线、状态栏计数、F8 | [lint](../design/editor/lint.md) |
| lint 第 2 步 | `RK_PROBLEMS`；本机工具（Python、JS、Shell、Go）；问题列表；“修复问题” | 同上 |
| lint 第 3 步 | 一轮结束后的检查；待验收栏的“新问题” | 同上 |
| F3 | FTS5：会话全文搜索、对话内 ⌘F | [feature-gaps](../design/product/feature-gaps.md) |

## 顺序

1. S1（行为不变的拆分）。
2. U12：折叠块和符号 → 查找 → 备份。
3. lint 第 1 步 → 第 2 步 → 第 3 步。
4. F3。

F3 和前三步没有依赖，可以提前。

## 完成标准

- `type-src` 和现有按键、滚动基准不退步。
- `test_lint`：“错误”级规则在 ycode 的 `src/`、`sqlite3.c`、Winc 源码、67 种语言样例上**一条不报**。
- `fuzz_lint`、`fuzz_checkers` 各跑 60 秒无崩溃。
- 自测：agent 一轮引入一个括号不配对的文件 → 待验收栏出现“1 个新问题” → “让 agent 修”把问题放进输入框（不自动发送）。
- 自测：搜索一句只在某个旧会话正文里出现的话，能找到并定位到那一条。

## 不做

- lint 第 4、5 步（配置文件规则、重复定义、提示级、相对 import、Markdown 链接）：第 7 批。
- 文件内重命名、词补全：第 7 批。
- 未定义的名字、类型、任何跨文件分析；TypeScript 的工具检查。
- 过不了零误报门槛的语言：从白名单拿掉，不放宽规则。
