# 第 32 批：YKit 的新部件，和上游 CUI 同步

[计划总览](README.md) · 调研（只在本地）：`research/ycode-CUI同步分析.html`、`research/ycode-YKit组件接入分析.html`

**状态**：2026-12-28 用户同意开工（“按照你的推荐来”）；分支 `ycode/kit-widgets-cui-sync-554`。

## 用户定的（2026-12-28）

- 顺序：先做不用等同步的三个部件（A），再同步 CUI（B），再做要改 core 的三个部件（C）。
- 不等第 30 批，在单独的工作树里做。
- 标题栏用上游的窗口层，外观仍是我们自己画的；给 CUI 加一个小接口，标出“这里能拖”和“这是最大化按钮”。
- 看板和甘特图不做（清单用分组的样子，用户已经选过）。

## 步骤

每个部件单独提交，提交时就有 ycode 里的第一个用处；每一步做完都能停在那里。

| 步 | 内容 | 做到什么算完 | 状态 |
|---|---|---|---|
| A1 | `kit_confirm`：删除先问一句 | 设置各页、环境、stash、后台任务都用它；自测 ASKS | 做完 |
| A2 | `kit_time_field`、`kit_date_field`、`kit_weekdays`；自动化的表单 | 能选一周里的几天；写着接下来三次什么时候；写错的 cron 当场说。自测 AUTOWHEN | 做完 |
| A3 | `kit_pairs`：一行一行的名字和值 | MCP 的环境变量和请求头、自定义 agent 的环境变量用它；重名和不合法的名字当场说；密钥默认遮住。自测 PAIRS | 做完 |
| B1 | 合并（不是 rebase）上游 CUI 最新的提交 | CUI 的测试全过（窗口位置那项除外）；中文输入手动试过 | 做完；中文输入还没有手动试 |
| B2 | YKit 跟上新的 CUI | `tools/check.sh` 过；截图的差别一页一页看过 | 做完（YKit 0.29.0） |
| B3 | ycode 换指针，不改功能 | 全量 `tests/run.sh`、`tests/bench.sh`、交叉检查 | 做完（数字在 `docs/testing.md`） |
| B4 | 用上新接口：帧函数、“选中的行总看得见”、跨线程唤醒、Windows 的贴靠布局 | 每项单独提交，YKit 全部截图对比 | 做完；Windows 上没有真机试 |
| B5 | YRemote 对齐到同一个 CUI 和 YKit | `tools/sub.sh` 说一致 | 做完：CUI、YKit、ybase 三个一致（libyremote 两边本来就不同，ycode 的旧，没有动）（YRemote 的分支 `yremote/cui-sync-32`，没推送；它的检查全过，六项要设 `YREMOTE_LAB_UNLOCKED=1`，因为当时屏幕锁着） |
| C1 | `kit_image_compare`：Git 里改了的图片 | 不再是一行英文 `(binary file)`。自测 DIFFPIC | 做完（YKit 0.30.0） |
| C2 | `kit_commit_graph`：历史里的分叉和合并 | `RK_LOG` 带上父提交和引用。自测 GITHIST | 做完（YKit 0.31.0） |
| C3 | `kit_hex`：二进制文件 | core 只读开头的 1 MB（`RK_FILEBYTES`）。自测 HEXVIEW | 做完（YKit 0.32.0） |

以后再定：关系图和时间线、带菜单的按钮、状态标签。

## 做的时候定的

- **不做一个“日程”部件**：什么时候运行的规则是 ycode 的，表单在 `bots.c` 里用三个小部件拼；YKit 不知道 cron。
- **不包 CUI 的 `cui_kv_pair`**：它的值最长 255 字节，放不下常见的令牌。
- **A3 顺带修的**：请求头写成 `Authorization:Bearer x`（冒号后面没有空格）以前保存时悄悄丢掉；agent 的变量里有换行的值，以前一拨开关就断成两截；小写的名字（`api_key`）以前不算密钥，值会发给窗口。
- 删 bot、删会话、删工作树仍用对话框：要列出内容，或者有选项。bot 的技能从菜单里删，菜单关了没有按钮可贴，也用对话框。
- **选中的行滚到看得见**用 YKit 的 `kit_reveal_row`，不直接用上游的 `cui_scroll_reveal`：后者要那一行已经排过版，虚拟列表里看不见的行没有。
- **YKit 的文字里太长的词总是断开**：上游改成要的才断，不断的时候一行最窄就是最长的那个词，长的审批卡片会被撑出窗格（全量测试发现的）。
- **提交图只画当前分支的历史**（和以前的列表同一批 50 条），不列全部分支；点一行直接打开那次提交，不再有单独的“查看”。
- **十六进制只看不改**：改二进制文件不是 agent 控制台的活。
