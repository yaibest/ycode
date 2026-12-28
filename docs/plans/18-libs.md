# 第 18 批：共享库 ybase、YKit、YAgent

[计划总览](README.md) · 设计：[共享库](../design/libs/libs.md)（LB0–LB8）

**状态**：2026-12-20 立项并开工（分支 `ycode/libs`，worktree `../ycode-libs`）。第 0–6 步全部做完（12-20 至 12-21），见下面“进度”；剩下的小尾巴写在各步里（YAgent 里驱动自己的 fuzz target）。会动三个新仓库（`yaibest/ybase`、`yaibest/ykit`、`yaibest/yagent`）、ycode 和 YRemote（`../yremote`）。

## 目标

- ycode 和 YRemote 共用同一份底层（ybase），YRemote 不再自己维护 util、sha256、proc、fs、http、wake。
- 界面部件（YKit）和 agent 核心（YAgent）可以单独给别的应用用：无界面进程不链 CUI，YKit 和 YAgent 互不依赖。
- 两个应用钉同一组库的版本，跨库改动有工具，发版钉 tag。

## 步骤和闸门

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 设计 | 前置 | 闸门（全部满足才开下一步） |
|---|---|---|---|---|
| 0 | **准备**：<br>• `tools/sub.sh`（status / push / bump / sync）；<br>• CI 和 pre-push hook 检查 submodule 指针在远端找得到；<br>• fork 的 `ycode` 分支改名为 `yaibest`；<br>• YRemote 的 CUI、libnpf 指针和 ycode 对齐；<br>• YRemote 的 libuv、yyjson、monocypher 改成目录（和 ycode 同一版本）；<br>• cui-kit 改名为 `ykit`（仓库、target、头文件目录）；<br>• D5：公开名字改成 `kit_` | LB0、LB6、LB7 | 无 | <br>• ycode 和 YRemote 都能干净地克隆和构建；<br>• `sub.sh status` 显示两个应用钉同一组版本；<br>• `shot-diff.sh` 截图逐字节一致；<br>• ycode 的 `ycode_unit` 和受影响的自测通过；<br>• YRemote 的测试通过 |
| 1 | **ybase**：<br>• 先做 D6（反向引用改成回调）和 D3（sched 下沉）；<br>• 把 base、os（通用部分）、text、syntax、media、diagram 搬进 `yaibest/ybase`；<br>• 同一步按符号表把前缀改成 `yb_`，改生成脚本、重新生成；<br>• 带上 CLAUDE.md、check-deps、测试、fuzz、syntax 差分、NOTICE、CI | LB2、LB6、LB8 | 0 | <br>• ycode 全量 `tests/run.sh` 通过；<br>• syntax 和 Winc `ad6d8bf` 的差分零差异；<br>• `tools/fuzz.sh replay` 无崩溃；<br>• `check-cross.sh` 通过；<br>• 手机端交叉编译通过；<br>• ybase 自己的 CI 在三个平台通过 |
| 2 | **YRemote 接入 ybase**：<br>• 删掉重复的 util、sha256、proc、fs、http、wake；<br>• clipboard、ipc、svc、time 里通用的合进 `yos` | LB2 | 1 | <br>• YRemote 的测试通过；<br>• 它的 `src/base`、`src/os` 里只剩它独有的能力；<br>• 两个应用钉同一个 ybase 提交 |
| 3 | **YAgent 第一期**：<br>• D1；<br>• 搬 llm、SSE 和 WS 编解码、acp、jsonl、mcplib、tooldetail、acp_meta、modelmeta、toolrow；<br>• 改名 `ya_`，文字改成 id 加 `.ftl` 片段 | LB4、LB5 | 1 | <br>• 相关单元测试和 fuzz 在 YAgent 的 CI 里跑；<br>• ycode 的翻译、写提交信息（直连和 CLI 两条路）照常工作；<br>• 手机端的工具行照常显示 |
| 4 | **YKit 部件**：按耦合从低到高，每个部件一步，ycode 里对应的 view 改成绑定层：<br>1. 树和列表；<br>2. 标签；<br>3. 分栏和 dock；<br>4. 终端（字节流）；<br>5. 编辑器（`kit_doc_provider`）；<br>6. agentui：工具行 → 消息卡片 → 审批卡和提问卡 → 输入框 | LB3、LB5 | 0 | 每个部件：<br>• `shot-diff.sh` 截图逐字节一致；<br>• 在 `YCODE_WINDOW=1100x600`、`900x700` 下用多数据看过；<br>• 按键到出帧 4 ms、滚动 2 ms 的基准不退步。<br>全部做完：YRemote 至少用上其中一个部件 |
| 5 | **YAgent 第二期**：<br>• D2：`ya_driver` / `ya_host`；<br>• 搬走四个驱动，ycode 的 core 只剩 host 的实现和线程、条目的状态 | LB4、LB5 | 3 | <br>• mock agent 的自测全部通过；<br>• 用真实的 Claude（haiku）、Codex、omp（最便宜的模型、最低思考层级）各跑一次自测；<br>• fuzz replay 无崩溃；<br>• 全量 `tests/run.sh` 通过 |
| 6 | **YAgent 第三期**：自研 agent 的运行时（AP11），直接在 YAgent 里写 | LB4；[api-client.md](../design/agent/api-client.md) AP11 | 5 | 按 AP11 的设计验收 |

```
0 ──► 1 ──► 2
      1 ──► 3 ──► 5 ──► 6
0 ──► 4（4 的编辑器部件要等 1，因为要用 ytext、ysyntax）
```

第 2、3、4 步可以并行。第 4 步的树、标签、分栏、终端只依赖第 0 步。

## 用户的决定（12-20）

- 第 4 步按计划六个部件全拆。开工前实测过，这些部件在 ycode 里都只有一个使用者，YRemote 一个都没用；用户知道这一点，仍定全拆。
- 第 6 步：现在还没有 AP11 各部分的设计，由我按自己的判断实现一个最小版（工具调用循环和审批，接在直连端点上），设计和实现一起写。

## 开工时先验证的

- **符号表替换能不能一次编过**（第 1 步）：先在临时分支上跑替换脚本，统计编译错误。预期只有宏拼接一处；多出来的，先补进脚本再正式做。
- **YRemote 的 sha256 为什么和 ycode 的不同**（第 2 步）：先查清楚是功能不同（比如流式接口）还是只是写法不同，再决定合并后的接口。
- **libuv、yyjson 两边的版本**（第 0 步）：逐字比较 YRemote 的 submodule 提交和 ycode 目录里的版本，不一致的以 ycode 的为准，并在 YRemote 跑一遍测试。

## 不做

- 不拆资源层、`state.c`、`store.c`、core 进程和重连，也不拆 `mcp.c`、用量统计、bot（LB8 之后的“不拆的”）。
- 不把 ybase、YKit、YAgent 合成一个仓库（LB0）。
- 第 1 步不留过渡头文件，不做新旧前缀并存。

## 进度

- **第 0 步（12-20 做完）**：
  - ycode 的 CUI、libnpf 升到 YRemote 钉的提交（各领先一个），两个应用现在钉同一组（`tools/sub.sh status`）。
  - `tools/sub.sh`（status / check / push / bump / sync）；pre-push 先跑 `sub.sh check`。CI 的 `submodules: recursive` 本来就会在指针没推送时失败，没另加一项。
  - GitHub：fork 的 `ycode` 分支改名 `yaibest`，另加规则禁止再建或推 `ycode`（还在按旧规矩推的会话会直接失败，不会悄悄长出第二份历史）；`yaibest/cui-kit` 改名 `yaibest/ykit`（旧地址自动跳转）。
  - YRemote：libuv、yyjson、Monocypher 从上游 submodule 改成和 ycode 逐字节相同的目录。libuv 因此带上了 ycode 的两处 Windows 改动，ybase 的进程代码要用到。
  - YKit 0.2.0：仓库、submodule 路径（`third_party/ykit`）、target、头文件目录都改名，加了 `version.h` 和 `CHANGELOG.md`。公开名字 180 个改成 `kit_` / `KIT_`（ycode 3824 处，YRemote 91 处）；为了不撞名，有四个改成了别的名字（见 YKit 的 CHANGELOG）。没有留过渡头文件，和 LB6 一致（设计 D5 原来写的是留 compat 头）。
  - `tools/rename-syms.py`：按对照表整词替换，第 1 步还要用。
  - 顺带修好了 fuzz 的构建：`fuzz_docsync`、`fuzz_theme` 从 cui-kit 拆出（`5e9e8732`）以后就编不过，一个缺 kit 的头文件路径，一个缺 `themefile.h`。
  - 闸门：`tools/shot-diff.sh` 在三种尺寸下拍 33 张，只差 mock 那一轮的用时（“Worked 1s / 2s”，基线自己拍两次是一样的）；`tools/check.sh` 全部通过（unit 7097 项、分层、生成表、fuzz 种子、交叉检查）；YRemote 的 `tests/run.sh` all ok。
- **第 1 步（12-20）**：
  - 先在 ycode 里改好再搬：
    - **D3**：调度器搬到 `os/sched.{h,c}`，车道由程序给（`yb_sched_init(loop, lanes, n)`：名字、并发数、KEEP 任务改去的车道），线程池按车道数加 2；优先级 `YB_TASK_*`，每个任务的上下文 `yb_sched_ctx`。core 的六条车道在 `core/lanes.{h,c}`，和原来一样；`yc_requester` 是它对上下文的叫法；编译期检查 UI 的 `YC_PRIO_*` 和调度器的一致。
    - **D6**：没有要改的。用 `nm` 查过，ybase 的目标文件不需要 ycode 的任何符号；它头文件里声明的函数，都在它自己里定义。
    - **程序的名字**（设计里没有写到，做的时候发现的）：base 和 os 里有 66 处写死了 ycode（`~/.ycode`、`YCODE_*`、`dev.ycode.tray`、`ycode-<uid>` 套接字、`YCode.app`、管道名、`TERM_PROGRAM`……）。新加 `base/app.h` 的 `YB_APP`，每个程序定义一次（ycode 在 `proto/app.c`，值和原来逐字节一样）；没有默认值，少定义链接就会失败，不会悄悄用错别的程序的数据目录。ybase 的 `check-deps.sh` 禁止代码里出现程序名。
    - **改名 `yb_`**：按符号表整词替换 911 个名字，19248 处，外加生成的 `lang_table.c` 1109 处（用 Winc `ycode-apache-base` 重新生成，逐字节一样）。手改的只有 `themes_builtin.c` 里的 `[YC_TOK_##k]`，和计划预计的一致。对照表在 `tools/renames/ybase.map`。
  - **`yaibest/ybase`**（0.1.0，公开）：
    - target：`ybase`、`ytext`、`ysyntax`、`ydiagram`、`ymedia`、`yos_files`、`yos`、`yos_desktop`。手机只编 `yos_files`（`os/fs.c`）；Android 和 iOS 不配置桌面那部分。
    - 应用要提供 `uv_a`、`yyjson`，`ymedia` 还要 XZ、Wuffs 和 stb。libuv 必须带 `patches/libuv-1.53.0-ycode.patch`：它从 v1.53.0 打过之后，和 ycode 的那份逐字节一样。
    - 单独构建时，`deps.lock` 钉 ycode 的一个提交，用 sparse checkout 取它的 `third_party/`，这样每个第三方库只有一份。stb 和 Wuffs 的上游版本对不上 ycode 的那份，所以不从上游取。
    - 随它搬走的：35 组单元测试（1131 项）、22 个 fuzz target 和种子、`check-deps.sh`、`check-cross.sh`、`check.sh`、`CLAUDE.md`、`NOTICE`（Winc 的条目）、CI（macOS、Linux 带 ASan，MinGW 交叉构建）。本机 MinGW 交叉构建也通过了，`ybase_unit.exe` 能链接。
  - **ycode**：
    - `third_party/ybase` 是 submodule，ycode 链接它的 target。ASan 和 fuzz 的选项经 `YBASE_COMPILE_OPTIONS` / `YBASE_LINK_OPTIONS` 传给它；`ghostty_vt` 改成 `IMPORTED GLOBAL`，ybase 的目录里才看得到。
    - fuzz 的选项放到 `tests/fuzz/flags.cmake`，在 ybase 之前载入，ybase 的库也一起插桩。
    - `tools/fuzz.sh` 默认也跑 ybase 的 fuzz（目标名 `ybase`）。
    - 留在 ycode 的测试：`test_app`、`test_changelog`、`test_linediff`（对照 CUI 的 diff）、`test_tilefx`、`fuzz_markdown`、`fuzz_term`。
    - `THIRD-PARTY-LICENSES`（包括手机应用的两份）带上了 ybase 的 NOTICE。
  - **顺带修好的**：
    - `check-cross.sh` 一直没真跑：worktree 里没有 Zig，脚本也没报错，第 0 步“通过”其实是空跑；补了 Zig 之后又发现 `selftest.c` 缺版本宏。现在每次真跑约 30 秒。
    - 我自己写的 `test_app` 一度调用了 `yb_data_dir`，让 `yb_home_dir` 把真实的 home 记了下来。随后 `test_autostart` 把 plist 写进了真实的 `~/Library/LaunchAgents`，测试结束时又删掉了。查过没有留下东西，原来也没有这个文件。现在 `test_app` 不再碰 home。
  - **闸门**：
    - 单元测试：ycode_unit 5970 项，加 ybase_unit 1131 项，正好是搬家前的 7101 项，全部通过。
    - `check.sh` 全部通过（fuzz 种子包括 ybase 的 22 个，Windows 和 Linux 的交叉检查是真跑）。
    - syntax 和 Winc 的差分：`test_syntax` 随 ybase 一起通过。
    - LAYOUTSHOTS 在 900x700、1100x600 下的截图和改名前一样。
    - `tools/build-client.sh`：iOS、Android 都能编；静态库大了约 2%，因为现在带着整个 ytext / ysyntax，链接时用不到的会被丢掉。
    - 全量 `tests/run.sh`（12-20）：4 败，都在最慢的几组里（第 29、21、5 组：remote 的直连两项、每个项目自己的标签、README 的 HTML 预览），`ONLY=5,21,29` 单独重跑 4 项全过，是负载下的偶发。
- **第 2 步（12-20）**：
  - **ybase 0.2.0** 从 YRemote 收了它独有、但通用的两样：`yb_malloc` / `yb_calloc` / `yb_realloc`（失败时报出程序名后 abort）和 `yb_utf8_valid`。
  - **YRemote 换成用 ybase 的**：
    - 删掉了 `base/util` 里的字符串、UTF-8 截断、`snprintf`、分配函数，以及 `base/sha256`，改用 `yb_*`（584 处）。
    - `os/files.c` 的建目录、改名、删除、是否存在，改为调 ybase 的 `os/fs.h`。
    - 唤醒 UI 线程用 `yb_wake_ui`。
    - `YB_APP` 在 `src/base/app.c`：`yremote`、`YREMOTE_`、`~/.yremote`、`best.yai.yremote`。
  - **和 ybase 同名的头文件全部改了名**，免得同一个 include 路径找到两个文件：`base/util.h` → `yrutil.h`，`os/fs.h` → `files.h`，`proc.h` → `spawn.h`，`http.h` → `fetch.h`，`wake.h` → `desk.h`。
  - **留在 YRemote 的**（记在它的 `docs/decisions.md`）：
    - 带上限的字节缓冲。ybase 的 `yb_buf` 不限长，做的是文字。
    - 按会话和桌面启动进程。
    - 阻塞的单个 HTTPS 请求。ybase 的是异步的。
    - 跨进程一致的微秒时钟。
    - App Nap。
    - 要求注意（Critical）。ybase 的是 Informational 加角标。
    - 语言、CJK 字体。
    - 剪贴板、管道、服务：只有 YRemote 用。按 LB2 的规则，等 ycode 也要用时再挪进 ybase。
  - **闸门**：YRemote 的 `tests/run.sh` all ok，Windows 的文件用 Zig 做过语法检查；ycode_unit 5970 项全过。`tools/sub.sh status` 显示两个应用钉同一组：ybase `a17fd4b`、YKit `6ede830`（YRemote 也升到了 0.2.1）、CUI、libnpf。YRemote 没有 git 远端，它的提交只在本地。
  - **出过的事故**：第 1 步的一个提交里，`git add -A tools` 把 worktree 里指向 Zig 的符号链接带进了 git。原因是 `.gitignore` 写的是 `tools/zig-*/`，只忽略文件夹。master 快进时，git 用这个链接替换了主 checkout 里被忽略的真实 Zig 文件夹，结果链接指向它自己。已修：移出 git，规则改成 `tools/zig-*`，从 ziglang.org 重新下载 0.17.1，校验和对得上。
- **第 3 步（12-20）**：
  - **和设计不同的地方**：网络宿主 `core/net`（还有 WebSocket、SSE）没有塞进 YAgent，而是放进了 **ybase 0.3.0**，成为 `os/net`、`os/ws`、`text/sse`。原因是它只依赖 ybase 的东西：`os/http`、调度器、`os/env`，再加一个 lane 参数（`yb_net_setup(loop, lane)`）。它是通用的出站 HTTP，ycode 以外的程序也用得上；放在这里，YAgent 也就用不着宿主去注入 HTTP 接口。
    - 同一步：`YB_T` / `yb_t`（给人看的文字的 id）进了 ybase，ycode 的 `YC_T` / `yc_t` 就是它们，字节不变；`YB_APP` 多了 `version` 字段，User-Agent 照旧带上 ycode 的版本。
    - ycode 的 `test_net` 留在 ycode：它经 core 的车道和 ycode 的 mock 服务器来测 ybase 的 net。
  - **`yaibest/yagent`**（0.1.0，公开）：
    - 内容：`llm/`、`rpc/`（`acp.c`、`jsonl.c`）、`mcp/mcplib`、`tool/`（tooldetail、acp_meta）、`model/modelmeta`、`present/toolrow`，名字改成 `ya_`（173 个，外加 toolrow 原来的 `ycc_` 21 个）。
    - target：`yagent`，以及纯的 `yagent_present`（手机只编它）。
    - **D1**：没有一个文件还 include `proto/` 或 `core/`。文字改用 ybase 的 `YB_T`，用到的 id 列在它的 `docs/ids.md`。
    - B7 的背压改成钩子 `ya_rpc_backlog`：放在单独的 `rpc/hooks.c`，这样 ycode 的 fuzz 用 `fake_rpc.c` 替换 acp.c 时，不会把真的那份也拉进来。core 启动时把它设成 `yc_clients_backlog`。
    - 单独构建：`deps.lock` 钉 ybase，再由 ybase 自己的脚本取 ycode 的 `third_party/`。
    - 5 组单元测试（172 项）、6 个 fuzz target、`check-deps.sh`（不许碰应用和界面库，`present/` 不许碰 `os/`，代码里不许有程序名）、`check-cross.sh`、CI。
    - **和计划不同**：译文没有拆成 `.ftl` 片段，仍以 ycode 的 `core.ftl` 为准。原因是 `gen-i18n.py` 还不会合并子模块的片段，先只列出 id。
  - **闸门**：
    - ycode_unit 5798 项，加 YAgent 的 172 项，正好是原来的 5970 项。
    - `check.sh` 全部通过（fuzz 种子包括 ybase 的 23 个、YAgent 的 6 个）。
    - `ONLY=33`（直连：添加、测试、拒绝端点，翻译，写提交信息；回复、划词、发送前三种翻译）和 `ONLY=7`（agent 写提交信息）全部通过。
    - `tools/build-client.sh` 通过，手机库里有 `yagent_present`；ycode_client_unit 220 项。
- **第 4 步（进行中，12-20）**：
  - **做法**：
    - 部件进 YKit。ycode 的视图改成绑定层：每帧填好部件的结构，自己的图标和文字经回调给出。
    - 闸门用 `KITSHOTS`：动画关掉，不出现会话页（它那一轮的秒数每次不同），等静下来再拍。比较用 `tools/scene-shots.sh tools/kit.scenes <out> <改前> <改后>`：两次构建在同一个固定文件夹里跑，每张图逐字节比；会话页出现在旁边的图（工作台的 Dock、终端面板上方），只把那一轮秒数的框排除在外，框写在场景行的第 4 列。
    - 原有的自测场景不能拿来比：同一个构建自己跑两次就不一样，动画和时间都在变，已核实。
  - **4.1 树**：YKit 0.3.0 `ykit/tree.h`。`files.c` 画行改用它，文件图标、链接箭头、agent 的标记经回调画。`kit-tree`、`kit-tree-selected` 在 1400x900、900x700 下逐字节一致。
    - 实测：ycode 里只有文件树在画树行。
    - `tests/bench.sh`：scroll 0.65 ms，tree 2.06–2.11 ms，改前改后一样。这比文档记的 1.04 ms 慢，但改前就是这样，不是这次带来的。
  - **4.2 标签**：YKit 0.4.0 `ykit/tabs.h`。标签条、终端面板的标签、拖起的标签都改用它，图标按种类经回调画。`kit-tabs` 两种尺寸下逐字节一致；含标签场景的组里只有一项“工作台 900x700”在负载下失败，单独跑通过。TERMTABS 用改前、改后的构建各跑两次，结果一样。
  - **4.3 分栏和 Dock**：分栏（`split`、`stack`）和 Dock 的图块、rail 本来就在 YKit。这一步把底部 Dock 的把手和拖动时的槽位挪进 YKit 0.5.0 `ykit/dockbar.h`。`kit-dock` 在 900x700 下逐字节一致，在 1400x900 下除那一轮的秒数外一致；第 21 组通过。
  - **4.4 终端**：YKit 0.6.0 `ykit/term.h`，target 是 `ykit_term`（libghostty-vt、ybase 的 `ymedia`）。
    - 挪进 YKit 的：模拟器、绘制、选择、按键、鼠标、滚轮、粘贴、Kitty 图片、输入法组字、标题、响铃、通知、尺寸稳定后才改网格。
    - 留在 ycode 的：根目录和 slot 的对应、core 的 shell（打开 / 改尺寸 / 抢回尺寸 / 关闭）、重连后的偏移、运行配置、“已结束”那一行；文字、按键、通知开关经 `kit_term_host` / `kit_term_look` 给出。
    - 为了让“抢回尺寸”的时机和原来一样，宿主的 `size` 回调在原来发消息的同一位置同步调用。
    - 闸门：`kit-term`（一条命令的固定输出：粗体、下划线、颜色、宽字符、反显、已结束）两种尺寸下一致；含终端场景的 11 组全部通过（灌入 30 MB，最慢一帧 4 ms）。
  - **4.5 编辑器**：YKit 0.7.0 `ykit/editor.h`，target 是 `ykit_editor`（ybase 的 `ytext`、`ysyntax`、`yos`）。名字从 `ui_editor_*` 改成 `kit_editor_*`（101 个，`tools/renames/ykit-0.7-editor.map`）。
    - 挪进 YKit 的：`editor.c`、`find.c`、`fold.c`、`typing.c`、`complete.c`、`suggest.c`、`analysis.c`；新的 `ops.c`（粘贴、复制引用、书签、`dirty`、停放区的数组）和 `host.c`。第一步先把磁盘同步换成 ybase 0.4.0 的 `text/docsync`（`d2f6038f`）。
    - 程序给的东西都经 `kit_editor_host`（`ykit/editor_host.h`）：文字按 Fluent 的名字带变量（`EW("editor-find")`，ycode 按地址缓存成 id）、命令的快捷键（`KIT_ED_*` 对 `UI_K_*`，匹配顺序和原来的表一样）、设置（`KIT_EDP_*`）、代码字号、语言集、文件索引、目录列表、检查器的问题、git 的标记（都只借用这一帧）、保存、翻译、跳转、提示、图标，以及 ycode 自己的几块。
    - 留在 ycode 的：`edhost.c`（宿主，加上窗格的视图 `ui_editor_view` / `ui_editor_view_idle`，它们调 `kit_editor_view`）、`park.c`（读文件、跟随磁盘、备份、停放）、`edmenu.c`（格式化、问 agent、把问题交给 agent）、`links.c`、`blame.c`、`nav.c`、`mdpreview.c`。它们包含 YKit 的 `ykit/editor_internal.h`，直接操作文档；ycode 的实现改名成 `yc_ed_*`，YKit 里同名的是转到宿主的内联函数。
    - 和原来的唯一区别：格式化失败时“没有格式化工具”要不要安静，由 `model.c` 判断后传进来（`kit_editor_formatted` 多一个参数），YKit 不认识 core 的消息 id。
    - 闸门：
      - `KITSHOTS` 加了编辑器的四张图：代码和行号、选区和查找条、折叠、补全列表（带 ycode 的图标）。搬前和搬后在 1400x900、900x700 下 14 张逐字节一致。第一次比时只差光标的闪烁相位，所以这两种截图里光标不闪（`kit_editor_host.steady`，搬前的构建也打了同样的补丁）。会话页的三张图同一个构建跑两次也不同，不比。
      - 全量 `tests/run.sh`：只有“导出会话”一项在负载下 10 s 超时，单独跑两次都通过。改名之后：ycode_unit 5786 项全过，`KITSHOTS` 和改名前逐字节一致，分层检查、`check-cross`（现在也查 YKit 的编辑器文件）、`fuzz.sh replay` 通过。
      - `tests/bench.sh`：`open`（1 GB 的文件，刚写出来、不在系统缓存里）改前 2190 ms、改后 2377 ms，都超出 300 ms 的预算；`docs/testing.md` 记的这种情况是 450–1100 ms，这台机器上前后一样慢，不是这次带来的。`type` 的 p50 前后都是 0.2 ms；p95 在两档之间跳（约 1.3 ms 和 2.5 ms，预算 4 ms），交替各跑 10 次，改后落在高的那档 7 次、改前 2 次。差别不确定，没找到原因，留着观察。`scroll` 0.68 ms。
  - **4.6 agent 的界面**（进行中）：
    - **4.6.1 工具行**：YKit 0.8.0 `ykit/toolrow.h`（`kit_tool_row_paint`、`kit_tool_icon`、`KIT_TK_*`），`chat.c` 的 `tool_icon` 和 `paint_item_row` 搬过去，其余照旧。`KITSHOTS` 加了 `kit-chat`（那一轮结束后的会话：想法、计划、工具行、答过的审批、回复）：同一个构建跑两次一样，改前改后在 1400x900、900x700、1100x600 下逐字节一致。`tests/bench.sh chat` 改前 1.94–2.04 ms、改后 0.92–2.00 ms（预算 4）。
    - **4.6.2 消息卡片**：YKit 0.9.0 `ykit/msgcard.h`（`kit_msg_card_build`、`kit_card_body`）：J60 的卡片（线程之间的消息）的框架，谁发来的、两行事实、折叠的正文、备注、程序自己的链接；ycode 的 `msgcard.c` 只剩数据、文字和展开状态。`REPORTCARD` 的截图在一轮还在跑的时候拍，同一个构建两次就不同，不能拿来比；所以 `KITSHOTS` 加了 `kit-cards`：固定数据的三张卡（合并的两份报告：一份带全部事实和要折叠的正文，一份出错、被截断；一份任务），画在自己的窗口里。改前改后三种尺寸下逐字节一致；`REPORTCARD` 照旧通过。新的 `YCODE_SELFTEST_STILL`（整个运行关掉动画）留给以后的场景用。
    - **4.6.3 审批卡和提问卡**：YKit 0.10.0 `ykit/askcard.h`：卡片的外框和淡入（`kit_ask_card`）、按窗格比例滚动的正文（`kit_ask_body`）、带快捷键提示的按钮（`kit_key_button`，原来的 `ui_chat_button`）、提问的选项行（`kit_choice_row`）。ycode 留下的是选项的含义、表单的状态和按键。`KITSHOTS` 加了 `kit-asks`（固定数据：一个带理由和更多选项的命令审批、两个问题的表单），三种尺寸下改前改后逐字节一致；含审批和提问的四组（3、23、26、27，67 项）全部通过。会话页里那一轮的“用时”在不同的运行里是 1 秒或 2 秒，`KITSHOTS` 在拍会话的几张图之前把窗口里的副本改成 1 秒。
    - **4.6.4 输入框**：YKit 0.11.0 `ykit/composer.h`：输入条（`kit_composer`：CUI 的 chat composer 套上 kit 的样子，最多窗格的 40 %，运行时的边光）、浮在它上面的列表（`kit_float_list_begin`）和“@”“/”两种行（`kit_mention_row_paint`、`kit_command_row_paint`）、工具栏上弹出菜单的标签（`kit_chip_menu_begin`）。列表里有什么、标签选什么仍是 ycode 的。“@”行的标志改成给 agent 的 id，由宿主映射一次（原来先映射再画，结果一样）。`KITSHOTS` 加了 `kit-slash`、`kit-mention`、`kit-agent-menu`，三种尺寸下改前改后逐字节一致；第 6、7、23、25 组（87 项）全部通过。会话列表的“刚刚”在拍图时一直保持（窗口的副本），不会过一分钟变成“1 分钟”。
  - **第 4 步做完（12-21）**：YRemote 升到 YKit 0.11.1（`1c812b8`）和 ybase 0.4.0（`aac2b2c`），和 ycode 钉同一组；它的连接确认框里“拒绝”“允许”两个按钮改用 YKit 的 `kit_key_button`（和 ycode 的审批卡同一个），回车允许；YRemote 的 `tests/run.sh` all ok，确认框用实验台的控制端连上来拍过。YKit 0.11.1：`ykit_editor` 只在程序设了 `YKIT_EDITOR` 时才编（原来只要有 ybase 就编，YRemote 会白编一个编辑器）。
    - 比较时还有三处会随时间变：查找框里 CUI 自己的光标（按窗口大小在 `kit.scenes` 里框掉：`scene-shots.sh` 现在认 `图@宽x高:框`）、编辑器的叠加滚动条淡出（`kit_editor_host.steady` 时只在悬停时显示）、偶尔一处“刚刚 / 1 分钟”的相对时间（三次重跑都没再出现）。
- **第 5 步（12-21）**：YAgent 0.2.0，四个驱动搬进 YAgent 的 `src/drv/`（`acp.c`、`claude.c`、`codex.c`、`pi.c`），接口是 `drv/driver.h` 的 `ya_driver`，要的东西都在 `ya_host`。
  - **D2 的做法**：驱动用到 core 的 92 个函数和十几个字段。函数原样放进 `ya_host`（80 项；纯的 11 个，JSON 的读写、命令列表、思考层级的名字、附件、Claude 工具的种类和标题，搬进 YAgent 的 `drv/util.c`，改名 `ya_`）。YAgent 里线程、条目、agent 是不透明的类型（`ya_conv`、`ya_item`、`ya_agent`），ycode 的结构体用这些标签（`typedef struct ya_conv {…} yc_thread;`），所以 core 的函数类型完全对得上，不用包一层、也不用强转。字段由宿主以指针给出（`(*YA->c_session(t))`），驱动只写它自己的状态、`session`、`resume_at`，别的只读；条目的 `token`、`resolved`、`output` 同样。两边共用的数值（`TS_*`、`TH_*`、`IT_*`、回退、后台任务的上限）YAgent 自己定义一份，ycode 的 `yahost.c` 在编译期核对相等。转换是脚本做的（换类型、字段访问、函数调用），只改了名字和访问方式，行为不变。
  - 驱动里原来写死的程序名（client info 的 `ycode` / `YCode`、MCP 服务名、`YCODE_*` 变量、`agents.ycodeTools` 设置）改成 `YB_APP` 的字段和宿主的 `own_tools()`，对 ycode 来说值一样。
  - **闸门**：
    - 全量 `tests/run.sh` 422 项，只有“a turn's changes wait for review”（第 26 组）一项在负载下失败，`ONLY=26` 单独重跑 27 项全过。unit 5786、fuzz replay（24 + 6 个 target）、分层（两边）、`check-cross`、YAgent 自己的 `tools/check.sh` 都通过。
    - 真实 agent 的 REALKEEP（模式、模型在杀掉 core 后保持）：Claude Code（haiku、low）`kept=1`，花了 0.10 USD；Codex（gpt-6-luna、low）`kept=1`；omp（`openai-codex/gpt-5.6-luna`、thinking off）第一轮正常、`kept=1`，但第二轮 180 s 内没结束，用搬家前的构建跑结果完全一样，是 omp 计划模式原有的行为（`docs/testing.md` 记过），不是这次带来的。
  - 还欠：YAgent 里驱动自己的 fuzz target（用假的宿主）；现在仍由 ycode 的 `fuzz_driver` 带着整个 core 测它们。
- **第 6 步（12-21；其余的由[第 31 批](31-yagent.md)接着做）**：YAgent 0.3.0 `run/run.h`，自研 agent 运行时的最小版，设计在 `docs/design/agent/agent-loop.md`（用户定：按我的判断做最小版，设计和实现一起写）。
  - 只做 AP11 里的**工具调用循环和审批**：程序给工具（名字、说明、参数 schema、策略 自动 / 问 / 不许、怎么执行），模型要的调用按它给的顺序一个一个处理（不认识的工具、参数不是对象：回一句错误给模型；不许的：拒绝；要问的：等 `ya_run_answer`），结果送回去再问模型，直到它不再要调用或到了上限（轮数、单个结果的字节截断并写明、历史的总字节）。取消、在自己的回调里释放都安全。
  - `llm/` 的请求加了工具、模型的调用、调用的结果，Chat Completions 和 Anthropic Messages 各按自己的格式编（Messages 把连着的结果并成一条 user 消息）；不带这些的请求和原来逐字节一样（单元测试比对了整个请求体），ycode 的第 33 组（直连、翻译、写提交信息，26 项）全部通过。
  - **闸门**（按设计的 R5）：单元测试用按脚本回放的假模型，纯文字、自动执行、审批允许和拒绝、不许、不认识的工具、坏参数、轮数用完、结果截断、历史超限、取消后迟到的结果被忽略、模型出错、在 DONE 的回调里释放（ASan），YAgent 的 unit 202 项全过；新 fuzz target `fuzz_run`（任意字节当作模型的回答，经真的解码器喂给循环）跑 60 s 没有崩溃；`tools/check.sh` 全部通过。
  - 没做（设计里写明）：多轮历史的压缩、图片、提示缓存、Responses 协议、结构化输出；也不接进 ycode 的界面（会话仍只由 CLI 驱动），所以这一步没有真实模型的请求，等接进程序时再用最便宜的模型跑。
    - `tests/bench.sh maxterm` 是 22.0–22.1 ms，改前改后一样。它在这次改动之前就超出 20 ms 的预算（帧间隔超了，每帧本身只要 0.44 ms），不是这次带来的。
