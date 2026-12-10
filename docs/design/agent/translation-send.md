# 发送前翻译（TS1–TS10）

[设计总览](../README.md) · [回复翻译](translation.md)

2026-12-10 定。**进度**：三步 12-10 都做完，实现说明在 `docs/chat-review.md` 的“发送前翻译”。和下面不同的地方：

- 重试和发原文没有新加 CMD，用 `CMD_TRANSLATE` 的 i1（`YC_TRANSLATE_SEND_RETRY` / `_ORIGINAL`），seq 是那条消息。
- “翻译中”没有放进线程摘要：标题栏从打开着的线程的最后一条消息的 `detail` 取（`ui_sent_translating`），会话列表里仍显示“运行中”。
- 输入框旁的“→ EN”点了打开设置的 Agent 页。
- 重启收尾只在条目读进内存时做（`state.c` 的 `install`）。

你发出的消息先自动译成设置的语言（默认英文），**agent 收到的是译文**；条目里同时留着原文和译文，界面上可以对照。翻译沿用回复翻译的文本任务（`agent/textjob.c`，TR2）和它的 agent、模型、思考层级设置。

它和回复翻译的区别：回复翻译只给人看、不进对话；发送前翻译的译文**就是**发给 agent 的话，是对话的一部分，所以存在条目里，不放进 `translations` 表，发出去以后不再改。

## 定下来的（12-10，用户）

| 问题 | 定的 | 在哪 |
|---|---|---|
| 开关 | 只有一个全局开关，默认关；不按 agent，也不按会话 | TS7 |
| 翻完以后 | 直接发出，不先预览 | TS2 |
| 失败时 | 可以重试，也可以直接发原文 | TS4 |
| agent 用什么语言回复 | 不管：不加“请用某某语言回复”之类的话 | TS1 |
| 目标语言 | 可以设置，默认英文 | TS7 |

## TS1 翻哪些消息

- **翻**：你自己发的消息（`msg_from == YC_FROM_OWNER`，不是报告），包括新线程的第一条（`yc_new_thread` → `cmd_prompt`）、排队的消息（轮到它时）、插话（`steer`）。
- **不翻**：
  - “/”开头的命令（命令名和参数是给 CLI 的，不是给模型的话）；
  - 别的会话、agent、bot、渠道、整理任务发来的消息（`YC_FROM_AGENT` / `_AUTO` / `_CHANNEL` / `_TIDY`）、报告（G41）、带卡片的消息（J60）；
  - 子 agent 的线程（`t->parent`）；
  - 额度恢复后自动续跑的那句 “Continue where you left off.”（`check_limits` 没有原话可用时）和 `YC_CONTINUE_TEXT`；
  - **原文已经是目标语言**（TS3）。
- 只翻你写的那段话。交接时带上的对话（`yc_handoff_make`）、点名角色的说明（J10 的 `named_note`）、异常退出后的提示（`YC_CONTINUE_NOTICE`）都是 ycode 自己加的英文，**包在译文外面**，不进翻译。
- 附件（文件、图片）照原样随消息发出。原文里的 `[Image 1]` 这类占位符要原样保留（提示词里写明，TS5）。

## TS2 发送链路

现在的链路是：`CMD_PROMPT` → `cmd_message`（agent 正在跑：插话或排队）→ `cmd_prompt`（建 `IT_USER` 条目，拼出 `p->text`）→ `turn_go`（checkpoint → 启动 agent）。

`cmd_prompt` 拆成两段，翻译夹在中间：

1. **记下消息**（不变的部分）：各项检查（agent 忙、并发上限、工作树没好）、`agent_next_apply`、新建 `IT_USER` 条目（`text` 存原文）、取标题、`turn++`、`turn_open`、`turn_from`，状态设为 `TH_STARTING`。
2. **判断要不要翻**（TS1、TS3）。要翻的话：条目的 `detail` 写成 `{"send":{"state":"waiting", ...}}` 并推送，开一个文本任务，在线程上记下 `t->send_wait`（条目的 seq、附件 JSON、任务 id），然后返回。线程停在 `TH_STARTING`，这时再发的消息会照常排队。
3. **发出去**（新函数 `prompt_send(t, seq, agent_text, files_json)`）：用 agent 该收到的文字（译文，或者不翻时的原文）拼出 `p->text`，也就是在外面包上交接、点名、续跑提示，然后 `turn_go`。

这和工作树还没建好时消息先等着（`t->wt_wait`）是同一个做法：条目先出现，turn 已经算开始，发送往后推。

**插话**：`steer` 遇到要翻的消息时，先建 `IT_STEER` 条目（`detail` 同上），翻完再调 `driver->steer`。翻完时这一轮已经结束，或者驱动不接受，就按现在 `yc_ev_steer_failed` 的做法把条目标成 `TS_SKIPPED`，把**原文**排进队列（轮到它时重新翻，多花一次，但不会把译文当原文显示）。

**排队**：现在只在轮到它时（`queue_start` → `cmd_prompt`）才翻，这时界面上能看到它在翻。提前在入队时翻好能省下这几秒，放进 TS10。

## TS3 原文已经是目标语言时跳过

纯函数 `yc_send_needs_translation(lang, text, n)`，放在 `agent/textparse.c`，有单元测试和 fuzz：

- 先去掉代码块（```` ``` ````）、行内代码（`` ` ``）、URL 和 `@` 提及，只看剩下的文字。
- 按目标语言的书写系统数“字母”：
  - 拉丁字母的目标（en、fr、de、es…）：剩下的文字里没有拉丁字母以外的文字（汉字、假名、谚文、西里尔字母、阿拉伯字母、天城文、泰文…）就跳过。标点、数字、emoji 不算。
  - 汉语：汉字占字母的 30% 以上就跳过。日语和韩语看假名和谚文，比例同上。
  - 其他语言：不判断，一律翻。
- 一个字母也没有（全是代码、路径、数字）：跳过。

这条规则省掉的就是“你已经用英文写了”这种最常见的情况，每条能省 3 到 5 秒。拿不准的情况一律去翻，最多多花一次钱。

## TS4 状态和失败

状态存在条目的 `detail` 里（TS6），值有这几种：

| state | 意思 | 线程状态 | 界面 |
|---|---|---|---|
| `waiting` | 任务排着队，或者进程刚起、还没出字 | `TH_STARTING` | 原文气泡下面一行“正在译为 English…”，译文区出骨架 |
| `running` | 译文正在流式到来 | `TH_STARTING` | 译文区流式显示 |
| `done` | 已经译好并发出去了 | 照常往下走 | 气泡角上有“已译为 English · haiku”，点了展开或收起译文 |
| `failed` | 失败、超时，或者被停止了 | `TH_IDLE` | `kit_alert` 写明原因，下面两个按钮：**重试**、**发送原文** |
| `original` | 翻译失败以后，你选了发原文 | 照常往下走 | 一行灰字“翻译失败，已发送原文” |

- **停止**：翻译中点输入框的停止按钮（`cmd_cancel`），就取消文本任务、杀掉进程，条目变成 `failed`（原因写“已停止”），线程回到空闲。
- **失败以后**：`t->send_wait` 还在，线程空闲，消息没发出去。
  - **重试**：`CMD_SEND_TRANSLATED`，i1 = `YC_SEND_RETRY`：再开一个文本任务，状态回到 `waiting`。
  - **发送原文**：`YC_SEND_ORIGINAL`：状态改成 `original`，用原文走 `prompt_send`。
  - 这时又发了新消息：先排进队列，队列标成暂停（`queue_held`），同时 toast“上一条消息还没发出去”。等失败的那条用上面两种办法之一发出去、这一轮结束以后，队列照常往下走。这样每条 `IT_USER` 后面都跟着它自己的一轮，turn 的计数、回退、checkpoint 都不会错位。
- **截断不能发**：原文超过 `YC_TRANSLATE_INPUT`（32 KB），或者译文碰到输出上限被截断，都直接算 `failed`（原因写“太长，没法完整翻译”），绝不能把半截译文发出去。这时可以发原文。
- **超时**：沿用文本任务的 120 s（`YC_TEXTJOB_SECONDS`）。发送挡在翻译后面，以后可能要更短的截止时间，先观察实际用时。
- **重启**：库里状态是 `waiting` 或 `running` 的条目，读进来时改成 `failed`（原因写“应用退出时还没译完”），属于启动收尾的一部分。`t->send_wait` 不跨重启：重试和发原文的命令直接从条目本身重建，原文取 `text`，附件取 `input`。条件是这个条目是线程里最后一条 `IT_USER`，而且之后没有开始过新的一轮。
- **删除线程、回退**：取消还在跑的文本任务，释放 `t->send_wait`。

## TS5 翻译任务

- agent、模型、思考层级沿用回复翻译的设置（`translation.agent` / `.model` / `.effort`），选择逻辑也一样（`yc_textjob_agent`、`yc_textjob_default_model`、`yc_textjob_default_effort`）。
- 系统提示复用 `yc_translate_system()`，另外加几条：
  - 这是写给编程助手的话，语气和意思要准，不要润色，不要加内容也不要删内容；
  - `[Image 1]` 这类占位符、`@` 提及、文件名原样保留。
- 用户提示：`yc_translate_prompt(lang, text, n, &cut)`。`cut` 为真时不发起任务，直接按 TS4 的截断处理。
- 执行目录用 `agents/translation/`，和回复翻译共用（都不用工具）。
- 和回复翻译共用文本任务的并发和队列上限（同时 2 个，排队 16 个）。队列满了直接算 `failed`（原因写“翻译排队已满”），可以发原文。

## TS6 数据：放在条目的 `detail` 里

`IT_USER` 和 `IT_STEER` 目前不用 `detail`（它是工具行的详情），而这个字段已经能存进库（`items.detail`）、能分页、能经 `EV_ITEM` 的 blob 传到界面（`ui_item.detail`）。所以**不改表结构，不改消息格式**：

```json
{"send": {"state": "done", "lang": "en", "text": "<发给 agent 的译文>",
          "agent": "claude-code", "model": "haiku", "error": null}}
```

- `text` 只在 `running`、`done` 时有；`error` 只在 `failed` 时有，内容是 `YC_T("core-…")` 的 id，或者 CLI 的原话。
- 流式期间，收到的增量最多每 33 ms 合并成一次条目推送（同 `TR_FLUSH_MS`）。消息一般很短，推送整条条目可以接受。
- `IT_USER` 的其他字段用途不变：`text` 是原文，`input` 是附件或卡片，`output` 是点名的角色，`title` 是发给谁。
- **原文和译文各在哪里用**：

| 用到的地方 | 用哪份 |
|---|---|
| 气泡、标题、复制、上箭头调历史、编辑后重发、搜索、导出 | 原文 |
| 发给 agent、换 agent 时的交接（`handoff.c` 读 `IT_USER` / `IT_STEER` 的地方） | 发出去的那份：`done` 用译文，其余用原文 |
| 额度恢复后续跑时重发上一条（`check_limits`） | 原文，重新翻一次（会多出一个新条目，显示的仍是原文） |
| 回退以后编辑重发 | 原文，重新翻 |

## TS7 设置

在“设置 › Agent › CLI”的“翻译”组里加两项（这一组的 agent、模型、思考层级两种翻译共用）：

| 设置 | 键 | 控件 | 默认 |
|---|---|---|---|
| 发送前翻译我的消息 | `translation.send`（`PREF_TRANSLATE_SEND`，开关） | 开关 | 关 |
| 发送时译成 | `translation.sendLanguage`（`PREF_TEXT_TR_SEND_LANG`） | 语言菜单（同 `TR_LANGS`） | English（`en`） |

- 说明里写清楚：发出去的是译文；每条消息会多花几秒；翻译用的 agent 可以和会话用的不是同一家，原文会发给翻译用的那一家（同 TR7）。
- 开关打开时，输入框旁边显示一个小标记“→ EN”，表示这条会被翻译。标记只是显示，点了打开设置，不做单条关闭（用户 12-10 定：只要全局）。
- core 读这两个键；设置按惯例加（`settings.h`、`settings.c` 的表和 `ROWS`、`.ftl`）。原设计 TR8 里的 `PREF_TRANSLATE_USER`（“也翻译我的消息”，只给人看的那种）仍然留在 TR11，和这里是两回事。

## TS8 界面

- **气泡**：显示原文，和现在一样。
- **气泡下面的状态行**（右对齐，小字，和气泡同宽）：
  - `waiting` / `running`：翻译图标加“正在译为 English…”，下面的译文区默认展开；
  - `done`：“已译为 English · haiku”，可以点；
  - `failed`：译文区换成 `kit_alert`（原因），加上两个按钮“重试”“发送原文”；
  - `original`：灰字“翻译失败，已发送原文”。
- **原文对照**：译文区在气泡下面，左边一条细线，顶上一行小字“发出的译文 · English · haiku”，右边是“复制译文”按钮。内容用 `cui_markdown` 渲染，流式期间 `.streaming = true`；第一个字到之前出 `kit_skeleton`，内容到了淡入。用 `kit_fold_progress` 开合（160 ms）。上下排，不做左右并排，窄窗口也不会挤。
- **展开或收起**是窗口状态，按（线程，seq）记，沿用 `views/translate.c` 的 `UI_TR_KEYS` 表。翻译中的那条默认展开；本次运行里刚翻完的保持展开，直到你收起；其他已经发出的默认收起。
- **线程状态**：标题栏和会话列表在这一阶段显示“翻译中”，不显示“思考中”。core 在摘要里多给一位 `translating`，界面不自己推导。
- **虚拟化**：`est_height` 给 `IT_USER` 加上状态行的高度，展开时按测量结果算。要在几十条消息、小窗口（`YCODE_WINDOW=900x700`、`1100x600`）下截图看。
- 文案全部放进 `.ftl`（en-US 和 zh-CN），不写英文字面量。

## TS9 测试

- **单元**：`yc_send_needs_translation` 的各种书写系统、代码块和行内代码、URL、空文本、非 UTF-8、截断的字符；`detail` JSON 的读写；`prompt_send` 包在外面的那几样（交接、点名、续跑提示）里，原文没有漏进去。
- **fuzz**：`yc_send_needs_translation` 并进 `fuzz_textjob`，或者单独一个 target。
- **自测 `TRANSLATE_SEND`**（mock Claude 兼做翻译，`YCODE_TEXT_RUN` 分支）：
  1. 打开开关发中文：先看到“正在译为”和骨架，再看到流式译文；mock agent 收到的是译文；气泡是原文；
  2. 发英文：不翻，直接发；
  3. “/”命令不翻；
  4. 翻译中停止 → `failed` → 发送原文 → agent 收到原文，状态为 `original`；
  5. mock 翻译报错 → 重试成功；
  6. 失败的消息还没发出去时又发一条：进入暂停的队列，先发的那条发出去以后它才走；
  7. 插话：翻完再插进去；
  8. 重启时还在翻译中的消息 → `failed`，重试能发出去；
  9. 换 agent 以后的交接里是译文；
  10. 截图 `send-translating`、`send-done-open`、`send-failed`，小窗口加几十条消息。

  在 `tests/run.sh` 里登记。
- **真实 agent**：Claude（haiku、low）跑一次，确认会话 agent 收到的是英文，翻译没有留下会话文件。
- 改完跑 `tools/fuzz.sh replay` 和 `tools/fuzz.sh 60`。

## TS10 以后

- 入队时就开始翻，轮到它时直接发。
- 按 agent 或档案设置（有的模型中文本来就好）、单条消息临时关掉。
- 发之前先预览、可以改译文再发。
- 失败时“放回输入框修改”（要能删掉还没发出去的那个条目）。
- 自动翻译回复（和 TR11 一起考虑）。

## 步骤

1. **core**：拆分 `cmd_prompt`，加 `t->send_wait`、`detail` 的状态、`CMD_SEND_TRANSLATED`、插话的翻译、停止和重启的收尾、交接改读译文；`yc_send_needs_translation` 和单元测试、fuzz。
2. **界面**：状态行、译文区、失败的两个按钮、线程状态“翻译中”、输入框旁的标记。
3. **设置**：两项；自测 `TRANSLATE_SEND`；真实 agent 跑一次。

每步做完，实现说明写进 `docs/chat-review.md`（翻译）和 `docs/agents-session.md`（发送链路），并在这里更新进度。
