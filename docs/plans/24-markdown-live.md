# 第 24 批：Markdown 所见即所得编辑

[计划总览](README.md) · 设计：[Markdown 所见即所得编辑](../design/editor/markdown-live.md)（ML1–ML9）

**状态**：2026-12-23 步骤 0–5 做完，在分支 `ycode/markdown-live`，没有合并、没有推送。还差要人试的两项：用拼音写一段（macOS），Windows 的输入法。实现说明在 [`docs/editor.md`](../editor.md)。

按键到出帧（Release，每帧在文件中间打一个字，机器同时有别的负载）：

| 文件 | 中位数 | p95 |
|---|---|---|
| 1 MB，约每 1 KB 一个标题 | 2.56 ms | 3.31 ms |
| 1 MB，约 5000 个标题 | 2.79 ms | 4.00 ms |
| 100 KB，没有标题 | 0.94 ms | 1.57 ms |
| 1 MB，没有标题 | 1.50 ms | 2.19 ms |

偶尔有一帧到 15–21 ms。`mdpreview` 滚动 p95 0.39 ms（开工前记录的是 2.09 ms，那次机器更忙，不能直接比）。`LIVE_MAX` 定为 1 MB。

## 目标

在预览里写完一篇有标题、列表、链接、代码块的中文文档，不用切回源码；保存后的 diff 里只有自己改的地方。

## 步骤和闸门

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 设计 | 前置 | 闸门（全部满足才开下一步） |
|---|---|---|---|---|
| 0 | 核对（写在 `tmp/`，不进产品）：片段的原文对照能不能覆盖多行段落、引用和列表的续行；一个写死的段落里点击、打字、拼音组字；量 100 KB、1 MB 文件按键时 `doc_flat`、`split`、排版各花多少 | ML2、ML7 | 对话的 Markdown 那批合进 master | 样例里每个偏移来回换算一致；数字写进这里，`LIVE_MAX` 定下来；做不到的先改设计 |
| 1 | 能编辑：CUI 的 `.edit` 和三个查询；YKit 的 `kit_editor_doc_*`；点击、拖选、方向键、打字、输入法、撤销；行内标记和 `#` 按元素显示；其余的块先整块显示原文；设置项 | ML1–ML4、ML8 | 0 | 自测 MDLIVE 的基本部分；`docs/` 全部文件“点进去再出来”逐字节不变；关掉设置时预览的截图逐字节一致；按键到出帧 4 ms 内；**用户用拼音写过一段** |
| 2 | 写作手感：回车、退格、Tab、补围栏、点任务框、⌘B 等；源码模式改用同一份规则 | ML5 | 1 | `mdedit` 的单元测试和 fuzz；现有的自测 EDITING 照过；快捷键没有冲突 |
| 3 | 表格按格子改；代码块在块里改；图片上方显示原文，粘贴图片 | ML6 | 2 | `mdcells` 的单元测试和 fuzz；改一格的 diff 只有一行；小窗口、宽表格看过截图 |
| 4 | 行首 `/` 插入、选中后的工具条、粘贴网页内容转 Markdown | [MI1–MI4](../design/editor/markdown-insert.md) | 3 | 自测 MDLIVE 里各自的用例；`mdhtml` 的单元测试和 fuzz |
| 5 | 收尾：文档、`NOTICE`、全量自测、fuzz、交叉检查、基准；Windows 上跑 MDLIVE 并试输入法 | ML9 | 3 | 全量通过；`tests/bench.sh` 的 mdpreview 不超过开工前 |

第 1 步最大，也最能说明这条路行不行；做完先用几天再往下。

试用后补的（2026-12-23）：表格旁的“+”条和行、列把手，代码块的语言列表，见 `docs/design/editor/markdown-insert.md` MI5、MI6。

## 每一步动哪里

| 步 | 主要文件 |
|---|---|
| 1 | CUI：`cui_markdown.c`（已经 1900 多行，对照和查询放新文件 `cui_markdown_edit.c`）、`cui.h`；YKit：`editor/doc.c`（新）、`editor.h`；ycode：`ui/editor/mdlive.c`（新：光标、键、点击）、`mdpreview.c`、`views/files.c`、`settings.c` |
| 2 | ybase：`text/mdedit.c`（新）；YKit：`editor/typing.c`；ycode：`mdlive.c`、`keys.c` |
| 3 | ybase：`text/mdcells.c`（新）；CUI：表格的格子；ycode：`mdlive.c`、`codeblock.c`；粘贴图片要一个写文件的 CMD |
| 5 | `docs/editor.md`、`docs/cui.md`、`docs/testing.md`、`NOTICE` |

## 风险

| 风险 | 怎么办 |
|---|---|
| 输入法组字时候选框跳、字闪 | 第 0 步就试，不留到后面 |
| 标记出现时字移动，点不准 | 按住鼠标期间不改显示（ML2）；第 1 步的闸门里亲手试 |
| 没有标题的大文件超预算 | 第 0 步量；按 ML7 的顺序处理 |
| 两套键的规则（源码、预览）慢慢不一样 | 只有一份 `mdedit.c` |
| 预览原来可以选中排好版的文字复制，现在复制的是原文 | 右键菜单“复制为纯文本” |

## 和别的批

不依赖第 23 批（空间），两批改的文件不重叠，先后都行。
