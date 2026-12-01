# 文档和代码结构（D，S2、S5、S6）

[设计总览](../README.md) · 计划：[第 2 批](../../plans/02-reclaim-deadlines.md)（D1、D3）、[第 7 批](../../plans/07-features-platform.md)（其余）

S1（拆 `editor.c`）在 [`editor/analysis-thread.md`](../editor/analysis-thread.md)，S3、S4 在 [`performance/ui-frame.md`](../performance/ui-frame.md)。

## 为什么文档是工程问题

这个项目的待办只存在于文档里（代码里没有一处 TODO / FIXME / HACK），而 CLAUDE.md 每次会话都被整个读入。它不属实的地方会直接误导后面的工作。

## 文档（D）

| 编号 | 问题 | 做法 | 级 | 状态（2026-11-30） |
|---|---|---|---|---|
| D2 | CLAUDE.md 118 KB，规则、架构、功能清单、变更记录混在一起 | CLAUDE.md 只留规则和约束、目录和层、构建和测试；实现说明进 `docs/`，按需读 | P1 | **已做**：现在 23 KB，实现说明拆进了 `docs/*.md`（未提交）。原目标是 15 KB 以内，没到，不再追 |
| D1（已做 11-30） | 不属实的内容 | 逐条改，见下表 | P1 | 下表已改完；K1 仍按“改代码”留在第 3 批 |
| D3 | `research/` 整个被 `.gitignore` 忽略，设计文档没有版本历史，工作树里也没有 | 纳入版本管理，只忽略 `research/winc-ref/`、`research/syntax-compare/` 这类大的参考图和生成物 | P1 | **已定并已改 `.gitignore`**（2026-11-30）：`research/`、`docs/design/`、`docs/plans/` 都进版本管理，只忽略 `research/winc-ref/` 和 `research/syntax-compare/`；`CLAUDE.md` 里“不进版本管理”那句同步改了。还没提交 |
| D4 | README 过时：3.9 MB、全量测试“约一分钟”、每个线程一个 shell、⌘D / ⌘E | 按现状重写“它做什么”一节 | P2 | 已做 12-01 |
| D5 | ADE 设计的进度说明停在 11 月 24 日，M6 写“未开始” | 文档开头加一行“进度以 `docs/` 为准”，不再维护两处 | P3 | 已做 12-01 |

### D1 还剩的

2026-11-30 对着拆分后的文件查的：

| 位置 | 写的 | 实际 | 处理 |
|---|---|---|---|
| `docs/known-issues.md` | 会话列表看不出层级 | 已修（`threadlist.c:224`） | 删条目 |
| `docs/known-issues.md` | C 的标题栏和面板栏有两组重复按钮 | 已修（`threadpage.c:148`） | 删条目 |
| `docs/known-issues.md` 缺口表 | Mermaid 无法预览 | 已做十一种 | 改成“PDF、Office” |
| `CLAUDE.md` 选型表和界面规则 | 文案在 `locales/` | 在 `src/ui/lang/locales/` | 改路径 |
| `CLAUDE.md` | 流式文本每轮 loop 合并成一条消息 | 代码是每个片段一条 | **规则留着，改代码**（K1） |
| `CLAUDE.md` | 关闭时等修改类任务最多 2 秒 | 没有这个上限 | **规则留着，改代码**（C4） |
| `docs/testing.md` | 内存约 125 MB、app 4.3 MB（2026-11-25） | 144 MB、5.8 MB | 加一行 11-29 的数字 |
| `docs/ui.md` 粘贴图片一段 | 缩略图还没做 | 已做（`look/thumbs.c`） | 改掉 |
| `docs/known-issues.md` | Linux 只在 Xvfb 里跑过第一个自测场景 | 另外已能在 Docker 里构建并打出 arm64 的包 | 补一句 |

### 这组设计文档自己的规则

- 条目做完：实现说明写进 `docs/` 对应的文件，把条目从 design 里划掉（或标“已做”和日期），plans 里对应的行打勾。
- 发现条目不属实（已修、或问题描述不对）：直接改 design，不留旧说法。
- `research/` 的报告不再回头改。

## 结构（S）

| 编号 | 问题 | 做法 | 级 | 量 |
|---|---|---|---|---|
| S2 | 重复：top-k 插入排序 4 份（`picker.c` 3、`composer.c` 1）；`shimmer_text` / `faded_text` 两份（`threadlist.c`、`chat.c`）；“悬停留到下一帧”3 处 | top-k 进 `text/fuzzy.c`（`yc_topk`）；后两个进 kit | P3 | 已做 12-01：`yc_topk_add`（5 处）；`kit_paint_sweep`、`kit_paint_fade_edge`。“悬停留到下一帧”只找到 `threadlist.c` 一处成形的写法，没动 |
| S5 | `model_apply` 约 265 行、`ui_tabs_strip` 约 200 行、`ui_picker` 约 170 行 | 改到这些函数时顺手按事件种类 / 阶段拆出静态函数，**不单独立项** | P3 | 不单独做（规则，见左） |
| S6 | `yc_theme_parse`（从 JSON 读主题）写好了但没有地方调用，也没有 fuzz target | **已定（2026-11-30）：接上**，做成自定义主题，见 [`custom-themes.md`](custom-themes.md)。`fuzz_theme` 先补 | P3 | 中 |

S2 的 top-k 在做 U4、U9（`@` 列表缓存、快速打开分片）时一起做，那两条本来就要动这几处。
