# bot

> 12-02 起 bot 和角色是一个东西（设计 [J7](design/roles/roles.md)，实现见 [`roles.md`](roles.md) 第 7 步）：下面说的 bot 记录、文件夹、自动化都是它的“家”，按需建；它的人设、agent、模型在 `roles.json` 里。下文里 `SOUL.md`、`CMD_BOT_CREATE` 的说法以那里为准。

设计在 `docs/design/bot/`，计划是第 6 批（`docs/plans/06-bot.md`）。

## 第 1 步：本地的 bot（2026-11-30）

- **记录**：schema 18 的 `bots` 表（id、名字、文件夹名、项目、agent、model、mode、暂停；`members`、`projects`、`limits` 留给后面几步）。core 的 `core/bot/bot.c` 持有列表（loop 上的），启动时在项目之后读入；没有项目的（上次在建文件夹时退出）删掉。`EV_BOT`（ver 是 bot 的 id，project 是它的项目，建文件夹期间为 0，s1 名字、s2 agent、s3 文件夹路径、i1 暂停）、`EV_BOT_GONE` 发给所有客户端；`EV_PROJECT` 的 i2 是 bot 的 id。
- **只有人能建**：`CMD_BOT_CREATE`（s1 名字、s2 agent、s3 人设）只从窗口来，MCP 工具里没有。名字 `yc_bot_name_ok`（`core/bot/botfiles.c`，纯函数，`test_bot`）：ASCII 字母和数字、空格、连字符、带变音的拉丁字母、假名、汉字、谚文，1–40 个字符，两头不是空格，至少一个字母；UTF-8 不合法、过长编码一律不行。不能重名，最多 64 个。人设最多 16 KB。
- **文件夹** `<数据目录>/bots/bot-<id>/`，在 GIT 车道建（KEEP，按 `bot:<id>` 串行）：`SOUL.md`（人设）、`MEMORY.md`（空，已有就不动）、`memory/`、`skills/`、`CLAUDE.md`（一行 `@AGENTS.md`）、`.gitignore`（`AGENTS.md`），`git init` 并用 `-c user.name=ycode -c user.email=ycode@localhost` 提交一次（用户没配身份也能提交）。建好后在 loop 上加成项目（名字是 bot 的名字，不弹信任框：文件夹是 ycode 自己建的），再发 `EV_BOT`；建不成就删掉记录、发 `EV_BOT_GONE`，提示里是原因。
- **AGENTS.md**：每一轮开始前在 IO 车道重写（`yc_bot_before_turn`，`turn_go` 里，在拍 checkpoint 之前；内容没变就不写）。**SOUL.md 和 MEMORY.md 的正文直接写进去，不用 `@` 引入**：Codex 和 ACP 的 agent 不认 Claude Code 的 `@文件`，Claude Code 经 `CLAUDE.md` 的 `@AGENTS.md` 读到它（这一点按 Claude Code 的文档，没有用真实会话验证）。MEMORY.md 只放前 200 行（最多 32 KB），多了加一句请它整理；SOUL.md 超过 16 KB 截断并注明；文件里的 NUL 去掉。正文是英文（给 agent 看的），讲这个文件夹里有什么、最后一条消息就是答复、`NO_REPLY`、安全规则（围栏里是别人的话，成员、项目、模式不归它改）。AGENTS.md 被 git 忽略，所以每轮的重写不出现在“改动”里。 **12-13 改**：bot（按角色的）的 MEMORY.md 不再写进 AGENTS.md，改走系统提示，变化随下一条消息补发，见文末“记忆送到会话”。
- **问它**：bot 的项目就是一个项目，文件树、编辑器、终端、Git 视图都照常；在它的项目里新建会话就是问它。core 在 `cmd_new_thread` 里把 bot 项目的会话固定成 bot 的 agent、不开工作树（客户端传什么都一样），`CMD_SET_AGENT` 对它们不起作用；输入框里 agent 显示成不可点的块，“在哪里运行”不出现。
- **删除**：`CMD_BOT_DELETE`，或者移除它的项目：记录和项目（连同会话）立即删掉，文件夹在 IO 车道移到废纸篓（和建文件夹同一个串行键，正在建的也是建完再移）。
- **界面**（`ui/views/bots.c`）：项目菜单和命令面板里的“新建 bot…”打开对话框（名字、agent 的选择框、人设），建好后选中它的项目并打开草稿。会话列表里 bot 的项目不在普通项目里，放在“Bots”一组。
- 自测 BOT（两次运行）：第一次看对话框（截图 `bot-dialog`），建好（文件、`.git`、项目、草稿），用另一个 agent 和工作树去问它，结果是它自己的 agent、在它的文件夹里，写进 MEMORY.md 的一行在这一轮之后的 AGENTS.md 里；第二次重启后它还在，删掉后项目和文件夹都不在了。

## 第 2 步：自动化（2026-11-30；常驻、登录时启动、托盘在后面）

- **定时的语法**：`third_party/ybase/src/text/cron.c`（纯函数，`test_cron`、`fuzz_cron`）：cron 的五段（分 时 日 月 星期），`*`、数字、名字（jan…dec、sun…sat，7 也是星期日）、范围、列表、步长；日和星期都限定时任一个满足（Vixie cron 的规则，带步长的星号算星号）。没有秒、`L`/`W`/`#`、RRULE。下一次的时间按月、日、时、分跳着找，不逐分钟走；五年内没有（2 月 30 日）就是“从不”。本地时间经调用方给的两个函数换算：core 用 `localtime_r` / `mktime`，单元测试用 UTC。**时区是这台电脑的**（设计里说“带时区”，第一版没有做每个自动化自己的时区）；夏令时跳过的那一刻当天不触发。
- 界面上的预设（每小时、每天几点、工作日几点、每周几几点）都写成 cron 存；读回时认得出来的还显示成预设，其余是“自定义”。
- **什么时候跑**：`yc_auto_decide`（`botfiles.c`，纯函数，`test_bot`）：没到就等；到了且在宽限内（默认 12 小时）就跑一次，**只补最近的那一次**（之前错过的都不补）；超出宽限记一条“错过”。下一次从现在算起。
- **core**（`core/bot/auto.c`）：每 60 秒看一次（`YCODE_BOT_TICK` 可改，自测用 1）；两次看之间隔得太久（超过 3 倍间隔加 60 秒，机器睡过）就先等 2 分钟。bot 暂停（`CMD_BOT_PAUSE`）或总开关 `bots.paused`（设置）时到点的不跑，`next_at` 留着，恢复后照上面的规则补或记错过。有能触发的自动化时 core 不因空闲退出（`busy()`）。
- **一次运行**：可选的检查命令（`$SHELL -c`，在 bot 的文件夹里，IO 车道，60 秒）不是 0 就记“跳过”和输出的头 200 字节，不花 token；然后在 bot 的项目里开一个以自动化命名的新会话，消息是一行 `[ycode event: schedule · <名字> · <时间>（· caught up, N min late）]` 加上提示。每个 bot 每小时最多 20 次，超了记“超出上限”。同时进行的最多 64 次。
- **运行记录**：schema 19 的 `bot_runs`（每个自动化留最近 100 条），状态：运行中、完成、失败（这一轮出错或被停止，附原因）、错过、跳过、结果不明、超出上限。会话的一轮结束时（`yc_ev_turn_ended`）更新。**core 退出时还在跑的不改**，下次启动时统一标“结果不明”（`yc_store_runs_unknown`），不重跑；会话被删的标失败。
- **界面**：项目菜单（当前是 bot 的项目时）和命令面板的“自动化…”打开对话框：暂停开关；每个自动化一行（开关、名字、cron 和下一次、上次的状态、现在运行、编辑、删除）；最近 50 次运行（时间、名字、状态、打开会话）；“添加自动化”和表单的“保存 / 取消”在对话框底部，不随内容滚动。数据是资源 `RK_BOT`（DB 车道读只读连接，版本变了才重新解析），改动类走 `CMD_AUTOMATION_SET` / `_DELETE` / `_RUN`。`EV_BOT` 的 i2 是最近一次定时（分钟），i3 是有没有在跑的，给托盘用。
- 检查命令是主人在自己的对话框里写的，保存就是确认；不像运行配置那样来自仓库，所以没有另外的确认框。
- 自测 BOTCRON（两次运行，`YCODE_BOT_TICK=1`，用 `test_next_in` 把到期时间拨到眼前，只在 `YCODE_SELFTEST` 下认）：按时的跑了、一小时前到期的补一次、超出宽限的错过、检查失败的跳过、卡住的那个在下次启动时是“结果不明”且没再跑，补过的也没再跑；截图 `bot-automations`、`bot-automation-form`（900×700）。mock agent 认 `quick`：只回一句、不调工具不问权限。

## 第 2 步的后半：常驻、托盘、登录时启动（2026-12-01）

- **托盘在常驻进程里**（第 11 批起；之前是单独的小程序 `ycode-tray`，已删）：`src/ui/tray/tray.c` 由 `ycode --core` 在主线程上跑，core 在同一进程的另一条线程上（进程模型、消息、退出和崩溃见 `docs/core.md` 的“常驻进程”几条）。它仍是客户端层的代码：只 include base、proto、os、`ui/lang`（和自己的 `ui/tray/tray.h`），不碰 CUI 和 core 的头；`check-deps.sh` 检查。图标的像素在配置时从 `packaging/icons/tray/*.rgba` 生成 C 数组，链进 `ycode`。
- **平台层** YKit 的 `ykit/tray.h`（2026-12-19 从 `os/tray.h` 挪进 YKit，名字 `yc_tray_*` 改成 `kit_tray_*`；YRemote 在窗口旁边用同一套，`desc.alone` 区分）：图标、用普通结构体描述的菜单、点了哪一行、图标状态（原样 / 加点 / 加警告）、系统的确认框、主循环和唤醒。`tray_mac.m`（`NSStatusItem` + `NSMenu`，accessory 程序不出现在 Dock，用 ARC 编译：菜单每次重建，手动管理会泄漏）；`tray_win.c`（第 7 批线 C，12-02）：隐藏的顶层窗口（消息专用窗口收不到 Explorer 重启时广播的 `TaskbarCreated`，收到就把图标加回去）上的通知区图标（`NOTIFYICON_VERSION_4`），左键、右键、键盘选中都弹出菜单，菜单每次按行重建，行的说明放在 Tab 后面（Windows 把它右对齐，像快捷键），子项前加空格缩进，`&` 换成 `+`（不然下一个字母带下划线）；点和警告直接画进图标的像素（红点、琥珀色三角，深色描边，深浅任务栏都看得见），用彩色图标；确认框是 `MessageBoxW`，按钮是系统自己的“确定 / 取消”。`ycode.exe` 和 `ycode-tray.exe` 在 Windows 上按 GUI 子系统链接（`/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup`，仍是 `main`），从资源管理器或登录时启动不再弹控制台；父进程重定向的输出照样拿得到（测试的 `$(...)`）。`tray_other.c` 是空的（Linux 不做）。
- **它是 core 的进程内客户端**（id 1，hello 的名字 `tray`）：core 只发给它菜单要的几类事件（`proto/route.c` 的 `yc_audience_tray`），它记下菜单要的几个字段（会话最多 4096 个），有变化才重建菜单；每 15 秒唤醒一次刷新“下一次”的时间。菜单：打开 ycode；**后台**一行（不可点：“后台：N 个会话在跑 · M 个在等你”，或“后台：空闲”）；窗口异常退出时“窗口异常退出，后台仍在跑 N 个任务”+“重新打开 ycode”，窗口无响应时“窗口无响应”+“重启窗口”（这两种图标加警告标记）；等你的会话（每组最多 8 行，多的“还有 N 个”，标题中间省略到 40 字）；Bots（下一次的时间、运行中、已暂停）；暂停所有 bot 的定时（设置 `bots.paused`）；登录时启动；设置…；退出 ycode。有东西等你时图标加一个点。
- **窗口**：打开窗口、打开某个会话、打开设置都是启动 `ycode` 本身（`--open-thread=<id>`、`--open-settings`）；已有窗口时新启动的那个只请 core 把已有的窗口提到前面（单实例，`docs/core.md`）。窗口异常退出时发一条系统通知（`os/notify.h`；macOS 要 app 包，开发构建没有通知，只有菜单行），并自动重开一次，第二次只提示不自动（防崩溃循环；`YCODE_TRAY_NO_REOPEN` 关掉自动重开）。“重启窗口”按 `EV_CLIENTS` 给的 pid 杀掉卡住的窗口（先核对是本程序，pid 可能已被复用），最多等 2 s 它真的没了（它的窗口锁跟着放掉）再启动新的。
- **退出**：有开着自动化的 bot 或在运行的会话时先用系统的提示框确认（“会停掉 N 个 bot 的定时”），然后发 `CMD_QUIT`：core 给窗口发 `EV_BYE`（窗口跟着退出），core 结束后托盘退出，整个进程结束。
- **什么时候有托盘**：常驻进程在就有（点 app 时窗口拉起它，登录项启动它）；设置“通用 > 启动 > 在菜单栏显示”（`app.trayIcon`）关掉时只是不显示图标（`yc_tray_show`），进程照样常驻。每个数据目录一个（就是 core 的 `run/core.lock`）。
- **登录时启动** `os/autostart.h`：macOS 和 Linux 是 `autostart_posix.c`（`~/Library/LaunchAgents/dev.ycode.tray.plist` 带 `RunAtLoad`，在系统设置的“登录项”里看得到；`~/.config/autostart/ycode-tray.desktop`），Windows 是 `autostart_win.c`（`HKCU\…\Run`）。**以系统为准**，不自己存：设置窗口“通用 > 启动 > 登录时启动”在设置进入视野时读一次（不是每帧读文件），托盘的菜单项也读它；登记的是 `ycode --core`（第 11 批起；plist 的第二个参数、`.desktop` 的 Exec 末尾、注册表值的引号后面）；托盘启动时发现登记的路径不是自己（app 被移动）或是第 11 批以前的 `ycode-tray` 条目就重写（`yb_autostart_follow`）。设计里 macOS 13+ 用 `SMAppService`：它要求是签过名的 bundle，开发构建用不了，所以统一用 LaunchAgent，13+ 上同样出现在“登录项”里。`test_autostart` 在临时 HOME 下写、读、跟随、关掉。
- 自测 TRAY（socket 连接，`YCODE_TRAY_TEST=<文件>`：托盘不建真的图标，把菜单按行写进文件，从 `<文件>.click` 读点击，确认框按 `YCODE_TRAY_TEST_CONFIRM` 回答，确认框、要开的窗口、通知和 `EV_CLIENTS` 记到 `<文件>.log`，`<文件>.stop` 让它退出 core）：窗口拉起的常驻进程里托盘一开始就在、写着“后台：空闲”；建了带自动化的 bot 后菜单里有它和下一次的时间；一个等权限的会话出现在菜单里和后台一行、图标加点；暂停后显示“已暂停”；点“退出”先问（答否，还在）；最后删掉 bot，窗口退出后常驻进程留着（`run.sh` 结束它）。第 11 批的 TRAYLOST、TRAYHANG、SINGLE 见 `docs/testing.md`。

还没做的：第一次打开定时时提示一次“要不要登录时启动”；图标的警告状态（断路器、渠道连不上，第 3 步以后才有）；Windows 的托盘（第 7 批）；bot 的模型和模式（记录里有列，界面上还不能设）；自动化接着某个会话跑（现在每次新会话）；渠道。

## 第 2b 步：记忆（2026-12-02，设计 [`design/bot/memory.md`](design/bot/memory.md) M1–M4）

- **行**（`core/bot/memlines.c`，纯函数，`test_memlines`、`fuzz_memlines`）：一条是一行 `- 日期 类型(范围): 正文 · from: 来源`，日期、类型、范围、来源都可以没有；类型 `Rule` `Prefers` `Decided` `Lesson` `Fact`，前三类和“以规则词开头的无类型行”（英文 always、never、don't、must、only、stop、from now on…，中文 总是、永远、不要、别、必须、只、以后、从现在起、今后、务必、禁止、不许、一律）是主人的。代码块里的、标题、段落、空行不算。身份 = 类型 + 范围 + 正文（去掉日期、来源、多余空白，ASCII 小写）。上限：256 KB、一行 1000 字节、2000 条，超出的原样保留不参与比对，对话框里提示。
- **记录**：`<数据目录>/bots/memory/<id>.md`，在家的文件夹外面。**一轮之前**（`yc_bot_before_turn` 先排 `yc_memory_before_turn`，和写 `AGENTS.md` 同一个串行键 `bot:<id>`）：家里没有别的轮次在跑时，文件和记录的差别是主人在两轮之间改的，收进记录、记一行“你”的历史；同时写一个标记 `<记录>.turn`。**一轮之后**（`yc_ev_turn_ended` → `yc_memory_turn_ended`，IO 车道）：`yc_mem_reconcile`：
  - 删掉的条目放回原处（跟在原来前面那一行后面；找不到放末尾；不放进代码块里，末尾的代码块没关就先关上）。
  - 一条删掉、一条新加、类型和范围一样、正文至少两个词相同且相同的占多的一半以上，算“改了它”：主人的轮次照改；不是主人的轮次，旧的和新的都不是主人的类型才照改，否则旧的放回、新的进“等你确认”。
  - 新加的：没有日期补今天的；不是主人的轮次加来源（会话的标题，自动化就是它的名字），主人的类型进“等你确认”。
  - 写回 MEMORY.md 前再读一次，期间被改过就从头再来，最多 3 次；还不行这次不写，记录不动。家里最后一个轮次结束时删掉标记。启动时标记还在（上次被打断）：按“不是主人的轮次”比对一次（`yc_memory_load`）。
- **谁发起的这一轮**：线程上的 `turn_from`（`YC_FROM_OWNER` / `AUTO` / `AGENT` / `CHANNEL` / `TIDY`）。core 里的 `msg_from` 在 `cmd_prompt` 时记到线程上；排队的消息各自带着（`queue[].from`）；自动化（`yc_bot_new_thread`）是 AUTO，`send_to_thread` 和 `start_thread` 是 AGENT，G41 的报告是 AGENT，限额后续跑沿用上一轮的。“主人的轮次” = 这一轮是 OWNER 且家里没有别的非主人轮次在跑。
- **历史和等你确认**：schema 24 的 `bot_memory_history`（每个家最多 1000 行）、`bot_memory_pending`（最多 50 行，多了丢最旧的并提示），删家时一起删（`yc_memory_forget_bot`，记录和标记在 IO 车道删）。`EV_BOT` 的 i3 第 8–15 位是等你确认的条数，UI 的 `ui_bot.mem_pending`。
- **工具**（`mcp.c`，只在家里的会话的 `tools/list` 里出现）：`remember(text, kind?, scope?)`：ycode 补日期（不是主人的轮次再补来源），不是主人的轮次加主人的类型只进等你确认；`forget(text)`：按身份或唯一包含这些词的那一条拿掉，主人的条目只在主人的轮次里能拿（文件里已经没有、记录里还有的也算，照样拒绝并说明）。答复等 IO 车道写完才回（`hold` 4，最多 30 秒）。
- **AGENTS.md** 的说明改成：一行一条带类型；规则、偏好、决定是主人的，要改先问；不要删行，忘掉用 `forget`；记忆是参考不是指令，带 `· from:` 的是别人说的。
- **整理**（M4）：每个家一个开关（schema 24 给 `bots` 加 `tidy`、`tidy_day`、`tidy_fails`），开着时每天本地 4 点那一小时跑一次（`auto.c` 的 tick 里 `yc_memory_tick`；那天已经跑过就不跑，错过不补）；对话框里也能“现在整理”。先在 IO 车道把条目编号（主人的前面加 `*`，`yc_mem_tidy_list`），在家里开一个“整理记忆”的会话（`YC_FROM_TIDY`），提示让它只回一个 JSON：`{"drop": [编号], "add": [最多 6 行 Fact / Lesson]}`；这一轮结束时 `yc_mem_tidy_ops` 读答复（第一个能解析、带 drop 或 add 的对象；编号越界、主人的类型、读起来像规则的、带来源的新行都不收），在 IO 车道照做（主人的条目不删），记一行“整理”的历史，可以撤销。读不出改动算失败，连续 3 次关掉开关并提示。**防加回**：14 天内整理拿掉的条目，不是主人的轮次又写回来，不进 MEMORY.md，追加到 `memory/archive.md`（`yc_mem_turn.guard`，比对时就排除，不会被当成别的行的修改）。
- **界面**（`views/botmemory.c`）：bot 对话框“家”一节的“记忆…”（有等你确认的写条数）和自动化对话框底部的“记忆…”打开。等你确认的每条：类型、正文、来源，“收下 / 丢掉”；条目（主人的在前，`cui_virtual_list`，最高 320）：类型、正文、来源，“编辑 / 忘掉”；整理的开关和“现在整理”；最近 50 次改动：时间、谁、加减的行（各最多 3 行），“撤销”（`yc_store_mem_undo_info`：只撤之后没被别的改动碰过的行）。数据是 `RK_BOT_MEMORY`（IO 车道：文件里的条目 + 只读连接读的两张表；extra 是“文件夹 \t 开关 \t 正在整理”），改动走 `CMD_BOT_MEMORY`。
- 自测 BOTMEM（mock Claude，`memory ops:` 让它写 MEMORY.md、调 `remember` / `forget`；`[ycode: tidy your memory]` 让它回 JSON；900×700，截图 `bot-memory`）：主人在两轮之间写的保留；主人的一轮删了规则（放回）、加了事实（有日期、没来源）、工具列出来了；自动化的一轮加的规则和偏好进等你确认（2 条）、事实带来源、`forget` 规则被拒、`forget` 事实成功；对话框里收下一条、再撤销；整理把带 fact 的几行合成一行、规则没动；自动化再写回被整理掉的行 → 进了 `archive.md`。

### 和设计不同的 / 没做的

- 编辑器里保存 `MEMORY.md` 没有单独认作主人的：只认“两轮之间改的”。轮次在跑时主人在编辑器里改的，会在这一轮结束时按这一轮的身份比对。
- 不是主人的轮次改普通条目（Fact、Lesson）照改（标来源），设计里没写清；主人的类型才拦。
- “等你确认”还没计入会话列表和托盘的“等你”，只在 bot 对话框的“记忆…”上写条数。
- 运行中的会话中途收到记忆的变化：照设计不做。

## 第 2c 步：bot 页（设计 [`design/bot/page.md`](design/bot/page.md)）

### P1 数据和 core（2026-12-03）

- **主对话**：schema 25 给 `bots` 加 `home_thread`。`EV_BOT` 的 `thread` 是它（指着的会话没了或不在家里时发 0），UI 的 `ui_bot.home_thread`。家里的草稿发出时 `CMD_NEW_THREAD` 的选择带 `"bot_home": true`：`cmd_new_thread` 建好会话后（发第一条消息之前）调 `yc_bot_home_claim`，这个家还没有主对话就记下它，否则它就是旁支对话。
- **换新的**：`CMD_BOT_HOME_NEW`（`yc_bot_home_new`）：主对话在跑时拒绝（`core-bot-home-busy`）；否则清掉指针，旧的记为 `carry_from`（只在内存里），下一个主对话建好时把旧的排着的消息搬过去（`yc_thread_take_queue`，搬完旧的那边空了；超过 `YC_QUEUE` 的丢掉）。旧会话不关，照旧在家里。
- **自动化跑进主对话**：schema 25 给 `automations` 加 `runs_in`（0 每次新会话，1 主对话），`CMD_AUTOMATION_SET` 的 JSON 和 `RK_BOT` 都带它。跑在主对话时，消息经 `yc_bot_send` 进主对话（在跑就排队，`turn_from` 是 AUTO）；没有主对话时开一个新会话并记成主对话。运行记录在“这个会话的一轮结束、而且这一轮是自动化发起的”时才算结束（`yc_autos_turn_ended` 加了 `turn_from == YC_FROM_AUTO`），主人在主对话里说的话不会被当成自动化的结果。排队的消息落盘时只存文字和文件，重启后排着的自动化消息算主人的（以后要的话在 `queue` 列里加 `from`）。
- **动态**：`RK_BOT_ACTIVITY`（DB 车道，只读连接，extra 是家的项目 id）：`bot_runs`、`bot_memory_history`、家里会话派出去的子会话（`threads.origin` 在家里），一条 SQL 的 `UNION ALL` 按时间倒序，最多 100 条：`at`、`kind`（0 运行、1 记忆改动、2 派出去的活）、`title`、`status`、`thread`、记忆改动加减的行数。运行有变化（`auto.c` 的 `changed`）、记忆写了历史、家里的会话 `start_thread`（`yc_new_thread` 的 origin 在家里）时失效。设计里写的“合并排序的纯函数”换成了这条 SQL。
- **等你**：`EV_BOT` 的 i3 第 16–23 位是家里在等你批准的会话数（第 8–15 位仍是记忆等你确认的），UI 的 `ui_bot.waiting`。家里会话的摘要一变（`yc_emit_summary` → `yc_bot_summary_changed`）就重发这个 bot 的 `EV_BOT`。
- **`/clear`**（12-04 用户要求）：在主对话的输入框里输入 `/clear` 就是“新的主对话”（`ui_bot_page_clear`，`composer.c` 的 `OWN_CLEAR` 先问它；明确输入的命令，不再弹确认），说明改成“新的主对话（保留人设和记忆）”；主对话在跑时照样发 `CMD_BOT_HOME_NEW`，由 core 拒绝并提示（`core-bot-home-busy`），停在原会话。旁支对话里 `/clear` 仍是新话题（家的草稿）。
- 自测 BOTHOME：草稿的第一条消息成了主对话；另一个会话是旁支；换新的（旧的第一轮还在跑时按钮被拒，测试等它跑完再要）后下一个草稿成了新的主对话、旧的还在；`runs_in` 为 1 的自动化跑进了主对话（家里没有多出会话，运行记录“完成”）；动态里有这次运行；家里一个会话等批准时 `waiting` 是 1。最后在主对话里 `/clear`（`ui_composer_test_command`）：显示家的草稿，发出后成了新的主对话，旧的还在（`cleared=1`）。

### P2–P4 页面、面板、自测（2026-12-03）

- **入口**（`views/chat.c`）：`ui_conversation_of` 画一个有焦点的会话时，会话在某个 bot 的家里（`ui_bot_page_bot`：会话或草稿的项目是有家的 bot 的）就画 bot 页（`views/botpage.c` 的 `ui_bot_page`），bot 页再用 `ui_bot_page_drawing` 标着自己去画会话本身。所以 C 的会话页和 A 的有焦点窗格都自动是 bot 页，不另加标签类型（设计里写的 A 的 `TAB_BOT` 没做：A 里就是这个会话的标签）。C 的会话页在 bot 页上不开它自己的面板（`threadpage.c`：`open` 里加 `!ui_bot_page_bot(t)`；12-13 起开，和 bot 面板占同一个位置，见 P5）。
- **标题栏**（`chat.c` 的 `header`）：bot 页上换成 bot 的头像、名字、“主对话 / 旁支对话 / 新话题”（旁支时“回到主对话”）、“已暂停”或“下一次 18:00”（`EV_BOT` 的 i2，UI 的 `ui_bot.next_min`）、“N 项等你”（点了打开面板，只有记忆在等时到“记忆”标签），然后是会话自己的状态和上下文，最后是 bot 面板的开关。不放文件、变更、终端（同一入口只出现一次，bot 页没有这些）。
- **宽度**：bot 页从主卡片的宽度算（`threadpage.c` 新的 `ui_main_width`：C 用 `c-card` 上一帧的宽度，否则窗口宽减侧栏），不从自己上一帧量的宽度算（第一帧按窗口宽估，FILL 的行会长到子项要的宽度，估大了就一直错，面板被挤出右边；窗格比卡片窄时取窗格的）。面板宽 340（设计写的 380 在 1100 宽的窗口里放不下：卡片约 790），会话至少 440，窄于 781 时打开的面板盖住会话；**来到 bot 页时（换了一个 bot，或者从别处回来）窄到会盖住的，面板先收起**，人先看到对话，点开关才盖上；盖住时在面板里点了一个会话或一条动态，面板收起、显示那个会话（不然选中了也看不见，它的条目也不会加载：自测 BOTMEM 在 900×700 下就因此读不到答复）。
- **面板**：顶上 `kit_segmented_in`（kit 新加：有宽度上限，放不下时几段平分宽度、标签在各自段里裁掉）切换五个标签和一个关闭按钮。
  - 对话：“新话题”（家的草稿）、“新的主对话”（主对话在跑时不可点；`ui_bot_page_dialogs` 里先确认，确认后发 `CMD_BOT_HOME_NEW` 并打开草稿）在列表上面；列表 `cui_virtual_list`（行高 40，高度跟内容走、不超过面板剩下的），主对话置顶写“主对话”，其余按最近活动，派出去的子会话（`driven` 或 `origin` 是它）缩进一级放在它下面；每行在跑一个点、等你一个琥珀色的点、右边“5m”。最多列 512 个，多的写“还有 N 个更早的没列出”。
  - 动态：`RK_BOT_ACTIVITY` 版本变了才重新解析，虚拟列表：运行（状态的词，`ui_bot_run_status_text`）/ 记忆（加减行数）/ 派出 · 标题，右边时间；点运行或派出打开那个会话，点记忆切到“记忆”标签。没数据时骨架，空时一句说明。
  - 记忆、自动化、设置：三个对话框的内容拆成函数（`memory_body`、`autos_body`、`role_fields`），对话框和面板共用：面板版 `ui_bot_memory_panel`、`ui_bot_automations_panel`、`ui_role_panel`，放在面板的滚动区里；按钮在对话框里进底部（`kit_dialog_footer`），在面板里是右对齐的一行（kit 新加的 `kit_actions`）。同一份状态：对话框正为另一个 bot 开着时面板里只写一句“关掉对话框再在这里编辑”。设置在面板里时模型、强度、上限上下排，“用它的 agent 的标志”单独一行；家那一节在面板里不显示“打开”“自动化…”“记忆…”（就在这页上），加了“显示它的文件夹”（`CMD_REVEAL`；设计写的“进入现在的项目视图”换成了在文件管理器里显示：家的会话现在总是 bot 页）。“拆掉它的家”的确认挪到了对话框外面（`unhome_confirm`），面板里也能用。
  - 自动化的表单多了“跑在：每次新会话 / 主对话”（`kit_segmented`，存 `runs_in`）；对话框里打开开关时也把 `runs_in` 一起发回去。
- **侧栏**（`threadlist.c`）：“Bots”一组每个有家的 bot 一行（`bot_row`，高 `KIT_TREE_ROW + 4`）：头像（角色的，没取到时名字首字）、名字（暂停时变暗，放不下时淡出）、在跑时头像右下一个点、“等你”（`waiting + mem_pending`）是右边一个琥珀色的数字；正在看的会话在这个家里时行是选中的；点了 `ui_bot_page_open`（有主对话打开它，否则打开家的草稿）。家里的会话不再在侧栏展开。
- **草稿**：`model_draft_choices` 在草稿是某个家的、而这个 bot 还没有主对话时加 `"bot_home": true`（P1 的约定），所以 bot 页上发出的第一条消息就成了主对话；有主对话以后家里的草稿是旁支（“新话题”）。
- 自测 BOTPAGE（两次运行，`YCODE_WINDOW` 1100×600 和 900×700）：侧栏画了 bot 的行；`ui_bot_page_open` 后画的是 bot 页（会话加面板），草稿的选择里有 `bot_home`；发出后成了主对话；12 个旁支后“对话”标签（截图 `bot-page`）；`runs_in` 为 1 的自动化跑完后“动态”里有它（`bot-page-activity`）；记忆、自动化、设置三个标签都画了（`bot-page-settings`）；“新的主对话？”（`bot-page-new`）；切到 A 后有焦点的窗格也是 bot 页（`bot-page-a`）；第二次在 900×700 打开时只画会话，点开面板后盖住会话（`bot-page-narrow`）。

### 侧栏的 Bots 区、新建一律带家、数据目录（2026-12-03）

- **位置**（12-03 用户：和会话分开、突出）：C 里在侧栏最上面、“会话”标题之上，自己的标题“Bots”和 ＋，最多 6 行再滚动（`threadpage.c` 的 `ui_threadpage_sidebar`）；A 里是侧栏底部会话面板上面的一个同样的折叠面板（`sidebar.c` 的 `bots_panel`，标题画法和会话面板共用，收起时也写着几项等你，最多 5 行再滚动，`M.bots_panel_closed`；会话面板算高度时扣掉它）。列表本身是 `threadlist.c` 的 `ui_bots_list`，标题归调用方。
- **Bots 区一直在**：标题右边一直有 ＋（“新建 bot…”）；一个 bot 都没有时是一张卡片（“你的 AI 队友”、一句说明、“新建 bot”按钮）；有的话每个 bot 一行：有家的照 P2；**没有家的也列出来**（`homeless_row`：暗色、右边“未启用”），点了问“启用 X？”（`ui_bot_page_ask_home`，确认框在 `ui_bot_page_dialogs`），确认后发 `CMD_BOT_CREATE`（s4 它的 id），家建好时（`ui_bot_arrived` → `ui_bot_page_arrived`）打开它的 bot 页。
- **新建的 bot 一律带家**：core 的 `YC_ROLE_SET` 加的是新 id 时，存好后马上 `yc_bot_create(…, id)` 给它建家（设置里“添加 bot…”、“复制成 bot”都走这条）；“新建 bot…”本来就建家。以前的、没有家的 bot 不动，在侧栏里显示“未启用”。“新建 bot…”建好后直接打开它的 bot 页（`ui_bot_page_open`）。
- **数据目录改成 `~/.ycode`**（12-03，`base/util.c` 的 `yb_data_dir`，三个平台一样，Windows 是 `%USERPROFILE%\.ycode`；`YCODE_DATA_DIR` 照旧优先）。还是开发版本，不做兼容：原来的目录（macOS `~/Library/Application Support/ycode`、Windows `%APPDATA%\ycode`、Linux `~/.local/share/ycode`）不再读、也不自动搬，要留的数据手动移过去。手动移过去以后，bot 家的项目在数据库里还存着旧路径：**启动时 `yc_bots_load` 把每个 bot 的项目改到 `<数据目录>/bots/<folder>`**（`yc_project_move`，12-04：否则 agent 在不存在的目录里启动，`uv_spawn` 报 ENOENT，看起来像是找不到程序）。另外 `acp.c` 启动失败且是 ENOENT 时看一次工作目录，不在就报 `core-cwd-missing`（“工作目录 … 不存在”），不再说成程序不存在。Windows 安装包卸载时可选删 `%USERPROFILE%\.ycode`。
- 自测 BOTPAGE 加了 `card`（没有 bot 时画了卡片，截图 `bots-card`）、`homeless`（拆掉家后它还在、暗着）、`reopened`（点了、“启用”后打开的是它的 bot 页，截图 `bot-start`）。
- **动画**（12-03，CLAUDE.md 的新规则“开合和切换一律有动画”）：bot 页的面板开合用 `kit_fold_progress`（`bp-panel`，160 ms）：面板按完整宽度排版、边长边露出，宽窗口里对话跟着变窄，窄窗口里被盖住的对话按原宽度排版、同时淡出（`kit_squeeze_opacity`）；面板的标签切换，分段的选中块本来就滑动，下面的内容按各自的 `kit_ease_progress`（`bp-tab-N`）淡入。自测 BOTPAGE 的第二次运行在点开面板后数“在路上”的帧（`ui_bot_page_test_moving`，至少 3 帧）。

## 没人在时：自动模式、一次运行的上限、重启后继续（J51、J50，第 12 批第 5 步，2026-12-05）

- **设置放在哪**：bot 的“家”那一行的 `limits` 列（schema 18 时就留着，一直没用），JSON：`auto`、`still_ask`（最多 32 行，每行 200 字节，多的不收）、`resume`、`turns`、`minutes`、`tokens_k`（0：用设置里的）。窗口用 `CMD_BOT_LIMITS` 存，`EV_BOT` 的 blob 带回；core 存之前按上限收拾一遍（`yc_bot_limits_set`）。自动化自己可以覆盖自动模式：`automations.auto_mode`（schema 30，-1 跟着 bot、0 关、1 开），自动化对话框里一个三段的分段控件。
- **一次运行的“链”**（`auto.c` 的 `chains`，最多 64 条）：自动化起一次运行时建一条：它的会话和它驱动的会话，一直到这些都停下来（每秒的 tick 看：会话不在跑、队列空或暂停，它驱动的也一样）。运行记录本身照旧在第一轮结束时结束（完成 / 出错），链比它长：报告唤醒主会话的那些轮也算在里面。
  - **自动模式**：链里的请求（主会话不是人发起的那些轮、它驱动的子会话），bot（或自动化）开了自动模式、链没到上限、不在“仍要问的”里（在标题和请求的文字里找，不分大小写）、有“允许一次”可选的，由 ycode 按“允许一次”答（`yc_permission_auto`，在 J11 的点名代答之后），卡片上写“自动模式代为同意”；链结束时运行记录的备注写代答了几个。问人的问题（没有“允许”可选）不代答，照 J52 到时拒绝。
  - **上限**：轮数（主会话在链里开的轮）、分钟、千 token（主会话和它启动的会话一共，`yc_spent_with_kids`），bot 自己的优先，0 用设置 `agents.runTurns`（40）、`agents.runMinutes`（120）、`agents.runTokensK`（0 不限）。每秒看一次，**报告要唤醒主会话之前也看一次**（`queue_start` 里的 `yc_autos_wake_ok`）：不然到上限的那一轮已经开始、又派出一个。到了：主会话的队列暂停（不再被报告唤醒），它再 `start_thread` / `send_to_thread` 被拒（写明“结束这一轮，说说做到哪了”），对话和运行记录各一条说明。测试用 `YCODE_RUN_SECS` 把时间上限换成秒。
  - **自动模式要有 token 上限**：打开时 bot 自己和设置里都没有，就把 bot 的设成 1000K，并在开关下面说一句。
  - J52 的“没人在”也包括链里被报告唤醒的那些轮（`unattended` 加了 `yc_autos_chain_bot`）。
- **重启后**（J50 挪来的）：启动时先取上次留着“运行中”的运行（`yc_store_runs_going`），它的会话有没结束的一轮（`turn_open`）时：bot 开了“重启后继续”，这次运行照旧算运行中、重新建链，会话被找到中断后（`interrupted_found`）以自动化的身份发“继续”，运行记录备注“中断后继续”；没开就标成新的状态 `YC_BOTRUN_INTERRUPTED`（“被中断”，黄色）。其余的照旧“不知道结果”。
- **界面**：bot 对话框“家”一节下面一组“没人在时”：自动模式开关（打开前确认，文案 12-05 给用户看过）、“仍要问的”多行框和它的说明（“方便你拦下常见的写法，挡不住有意绕开的”）、“重启后继续”、三个上限；随对话框的“保存”一起发。设置的“Agent 工具”一组加三个上限。自动模式开着的 bot 在侧栏那一行右边、bot 页标题上写“自动”。
- **自测**：AUTOMODE（第 8 组）：mock Claude 上的 bot 开了自动模式，它的自动化开的子会话要写文件，被代答、卡片上写着；把 `mock-output` 放进“仍要问的”再跑一次，不代答、到时被拒（截图 `auto-approved`、`bot-unattended`、`auto-confirm`，900×700 看过）。RUNCAP（同一次）：每收到报告就再派一个，轮数上限 3，正好 3 轮 3 个子会话后停下。RESTARTAUTO（第 10 组，socket）：两个 bot 的运行都在等审批时杀掉 core，开了“重启后继续”的接着做完，没开的标“被中断”。测试 bot 要能自己派活：`ui_role_test_dispatch` 打开它的“可以派活给别人”（J13）。
- 没做：系统通知（到上限时只写在对话和运行记录里；系统通知现在由窗口按“等你”发，core 没有直接发的路）；渠道触发的运行另一个开关（渠道还没有）。
- **12-05 一并修的两个缺陷**（AUTOMODE 跟在 RUNCAP 后面跑时暴露的）：
  - bot 的 id 在表空了以后会被重新用上（`INTEGER PRIMARY KEY` 取最大值加一），文件夹 `bot-<id>` 跟着重名；被删的那个 bot 的项目行还在（标了删除、等清理），路径一样，新项目插不进去（`path UNIQUE`），而 `yc_store_add_project` 失败时返回了 `sqlite3_last_insert_rowid()`——**别的项目的 id**：新 bot 的家就成了用户的项目 1，删这个 bot 时把项目 1 连同它的会话一起删了。现在：插入失败返回 0（`yc_add_project_named` 返回 NULL 并提示“这个文件夹的项目还在删除中”），bot 建家时文件夹名跳过任何项目行（包括已删的）用着的路径（`bot-<id>-2` …，`yc_store_project_path_taken`），池里建文件夹时磁盘上已有同名的也换一个。单元测试 `test_store` 断言冲突时返回 0。
  - 测试里删 bot（还有工作树的存储页、删技能）会把文件夹扔进**用户自己的废纸篓**：`YCODE_TRASH_DIR` 只有文件树的删除看了。现在每个平台的 `yb_trash` 先问 `yb_trash_test`（`os/trash_test.c`）：设了这个变量就移进那个文件夹。

## 默认关闭，和“只是角色”（2026-12-10）

bot 还在完善，先做成默认关闭；同时每个 bot 可以关掉“作为 bot”，就只是一个角色。

- **总开关**：设置 `bots.enabled`（`PREF_BOTS`，默认关；自测里默认开，自测原本都是照开着写的），放在设置“Agent › 角色”页最上面一组“Bot”。core（`yc_bots_on`，`core/bot/bot.c`）和窗口都读它。关掉时：
  - 侧栏的 Bots 区（A、C、工作台）整个收起：`kit_stack_section` 新加 `shown_id`、`hidden`、`gap_after`，`tree.c` 用 `kit_stack_section_shown_begin/end` 把标题和内容一起按 `kit_fold_progress` 收起或展开（C 里 Bots 下面的空隙改成它自己的 `gap_after`，跟着一起收）；
  - 命令面板和 macOS 菜单里没有“新建 bot”“自动化…”（`picker.c` 的 `command_off`），项目菜单里没有“新建 bot…”“自动化…”；
  - 家里的会话不画成 bot 页（`ui_bot_page_bot` 返回空），按普通会话显示；
  - 设置页叫“角色”，对话框标题、说明、“添加角色…”、“复制成角色”都换成角色的说法（`*-plain` 的文案），对话框里没有“家”和“没人在时”；
  - core 不建家（`yc_bot_create` 拒绝，`core-bots-off`），自动化不触发（`auto.c` 的 `can_fire` 加了 `yc_bot_shown`，到点的照 `bots.paused` 的规则补或记错过），托盘不列 Bots、退出时不因为 bot 确认。
  - 已有的家、记忆、运行记录都不动，只是看不见、不运行。
- **每个 bot 的“作为 bot”**：`roles.json` 的 `"bot"`（只在关掉时写 `false`，没有就是开；`test_roles` 断言写出读回不变）。只在总开关开着时出现在对话框里（第一行开关；bot 页面板里不显示）。关掉：不进侧栏的 Bots，对话框里没有家那一节，自动化不运行，设置的列表里标“只是角色”；**家原样保留**。
  - **什么时候建家**：`YC_ROLE_SET` 里，这个角色是 bot、之前不是（新建的也算）、总开关开着、而且还没有家时，才 `yc_bot_create`。所以总开关关着时新建的角色（对话框按总开关给 `bot` 的初值，写成 `false`）不建家；之后改成 bot 时建；关掉再打开时家已经在，不再建第二个。总开关从关到开时不给所有角色建家：没有家的 bot 照旧在侧栏显示“未启用”，点了才建。
  - `sessions`（在别的会话里使用）和它都关掉时，对话框下面提示“哪里都用不上”。
- `EV_BOT` 的 i3 加了第 2 位（值 4）：这个 bot 显示（总开关开、它的角色是 bot）；托盘按它列 Bots、算退出时要确认的 bot。改总开关时 core 重发所有 `EV_BOT`（`settings.c`），改角色时 `yc_bot_role_changed` 本来就重发。窗口不用这一位，自己按 `ui_bot_shown` 算（`bots.c`），设置一改马上生效。
- 自测 BOTSOFF（第 24 组）：关掉后 Bots 区不再构建、命令里没有 bot 的两条，设置页是角色的（截图 `roles-plain`）；这时存的角色 `bot` 是假、没有家；打开总开关并把它改成 bot 后建了家；改回只是角色，家还在、侧栏不列；再改成 bot，还是那个家，没有第二个。

## 家也是一个项目；换 agent 分三层（P5，2026-12-13，设计 [`design/bot/page.md`](design/bot/page.md) P5）

### P5a 文件、面板、只读、主人手改记忆

- **工作台和 bot 面板占同一个位置**（`botpage.c`）：C 的面板（工作台：抽屉里的文件、搜索、Git，文件标签，终端）在 bot 页上不再关掉（`threadpage.c` 的 `ui_cpage_split` 去掉了 `!ui_bot_page_bot`）。它的开合按 root 存（`session.c`），家有自己的一份。
  - `ui_bot_page_panel_open()` = 没收起、而且工作台没开（`bench()`：C 布局且 `M.panel_open`）。
  - bot 面板的开关（标题栏的 `h-bot-panel`、“N 项等你”）走 `show_panel`：工作台开着就关上它（只是这个 root 的），bot 面板出现。
  - 工作台关上（上一帧开着、这一帧关了，`BP.bench_was`）时 bot 面板也收起：关就是关，不自动换成另一种。`show_panel` 清掉 `bench_was`，自己关的不算。
  - 窄于 `PAGE_NARROW`（900）的卡片里工作台本来就盖住整页（C 的规则），bot 页那几帧不画；回来时算“重新来到”，bot 面板按宽度决定开不开。
- **标题栏**（`chat.c`）：普通会话的文件、变更、终端三个按钮拆成 `bench_ways`，bot 页也用（在会话状态和上下文后面、bot 面板开关前面）。普通会话的“面板”开关不放：bot 页的开关是 bot 面板的，工作台用它自己栏上的关闭。A 布局不变（文件在侧栏的视图里，本来就能用）。
- **只读**：编辑器打开家（`model_root_project(root)->bot`，root 是项目自己的）根目录下的 `AGENTS.md`、`CLAUDE.md` 时 `D.read_only = D.generated = true`（`park.c` 的 `doc_opened`）。改的时候提示 `editor-bot-generated`（`editor.c` 的 `replace`）；状态栏照样画锁（锁着、解不开），提示是同一句（`ui_doc_status.generated`，`chrome.c`）。core 也拒绝保存这两个文件（`yc_memory_save` 回 `EV_FILE_SAVED` 失败，`core-bot-generated`）。
- **编辑器里保存 `MEMORY.md` 是主人的**（`memory.c` 的 `yc_memory_save`、`OP_SAVE`）：`CMD_SAVE_FILE` 先问它（root 是某个家的项目文件夹本身）；`MEMORY.md` 不走 `files.c`，而是在这个家的串行键 `bot:<id>` 上：读出保存前的文件，写新的，“保存前 → 保存后”的差别（`yc_mem_diff`）记一行“你”的历史。
  - 没有轮次在跑（没有 `<记录>.turn` 标记）：记录直接换成新的文件。
  - 有轮次在跑：主人删的从记录里拿掉、加的并进记录（`yc_mem_undo` 反着用）；这一轮之前 bot 写进文件、还没比对的行不动，轮次结束时照旧按这一轮的身份比对（标来源、主人的类型等确认）。
  - 回 `EV_FILE_SAVED` 和普通保存一样。文本里有 NUL 时按普通文件保存（轮次结束时再比对）。

### P5b 换 agent：bot 的默认、单个会话、单个自动化

- **bot 的默认**：标题栏 bot 名字后面一个 `kit_dropdown`（`bp-agent`），列出可用的 agent；选了发 `CMD_ROLE` 的 `YC_ROLE_BOT_AGENT`（`roles.c`：换 agent，清掉模型、强度、速度，头像是旧 agent 的标志就换成新的，存盘，`yc_bot_role_changed(id, 旧 agent)`）。设置里改 agent（`YC_ROLE_SET`）同样把旧 agent 传过去。
- **跟不跟**：`yc_bot_threads_follow(project, role, was)`：家里身份是这个 bot 的会话，现在（或下一条消息要换到）的 agent 既不是 `was` 也不是新的，就是单独换过的，不动；其余照旧跟（没说过话的立刻，说过的从下一条消息起）。不另存标记：换过的会话换回 bot 当时的默认，就和没换过一样。
- **单个会话**（`core.c`）：`CMD_SET_AGENT` 对家里的会话放开。`who_in`：家里、身份是这个 bot 的会话收到普通的 agent id，就是“这个 bot 跑在这个 agent 上”（`t->role` 保留，复制进局部缓冲再交给 `switch_agent`，免得 `yb_replace` 用到被自己释放的字符串）；`role:<bot>` 是回到 bot 的默认。`cmd_set_agent`、`agent_next_apply` 都经它。
  - 新会话：草稿的选择里 `"bot_agent": "<id>"`（`model_draft_choices`，只在草稿上单独选过时带：`ui_thread.draft_agent_own`），`cmd_new_thread` 用它，身份仍是 bot。
  - 起始选项：`yc_role_want_on(role, agent, draft)`：跑在别的 agent 上时不带角色的模型、强度、速度（那是它默认 agent 的），权限上限照旧；`"bot_agent"` 从选项里去掉（`catalog.c` 也不把它记成人的偏好）。
- **界面**（`composer.c` 的 `bot_agent_picker`）：家里的会话，输入框的 agent 块可以点：“跟着 bot（X）”加上其余可用的 agent；显示 agent 的名字；单独换过的提示 `composer-bot-agent-own`。草稿没单独选时跟着 bot 现在的 agent 走。在跑的会话只显示（和别的会话一样）。
- **单个自动化**：schema 36 给 `automations` 加 `agent`、`model`、`effort`（NULL：跟着 bot）；`CMD_AUTOMATION_SET` 的 JSON 和 `RK_BOT` 带它们（不认识的 agent 当作没填；没有 agent 时模型和强度也清掉）。跑的时候（只有“每次新会话”；主对话照它自己的 agent）`own_choices` 拼成草稿的选择（`bot_agent`、`model`、`thought_level`）交给 `yc_bot_new_thread`。自动化表单在“跑在”下面多一个“运行在”的选择，选了别的 agent 后再出模型和强度（roles.c 的 `ui_agent_start_pick`，同“agent 本身”那一行的字段）。

### 自测 BOTWORK（1400×800，mock Claude）

工作台打开、bot 面板让开（截图 `bot-files`），bot 面板的开关关上工作台、bot 面板出现；`AGENTS.md` 只读、打字有提示（截图 `bot-agents-md`）；两轮之间保存的 `MEMORY.md` 成了记录；自动化的一轮写了一行、睡 6 秒（mock Claude 的 `memory ops` 加了 `sleep`），期间主人保存（删一条事实、加一条规则）：这一轮结束后删的没回来、规则在、没有等确认、这一轮的行带 `from:`；主对话换到 mock ACP 后仍是 bot，bot 改成 mock Codex：旁支的下一条消息跟过去，主对话不动；指定 mock ACP 的自动化开的会话跑在它上面、仍是 bot。

## 记忆送到会话：系统提示，每轮补差量（2026-12-13，设计 [`design/bot/memory.md`](design/bot/memory.md) M5）

原来 MEMORY.md 每轮重写进 `AGENTS.md`，但 Claude Code、Codex 只在会话开始时读它，续接（resume）也不重读，长期存活的主对话一直看着开始那一刻的记忆。现在：

- **记忆的样子**：`yc_bot_memory_view`（`botfiles.c`，纯函数，`test_bot`）：前 200 行、最多 32 KB（切在字符边界），多了附一句请它整理；空的是 `(nothing yet)`。每轮之前读 MEMORY.md 写 `AGENTS.md` 的那个 IO 任务顺便算出它，回到 loop 存在 bot 上（`yc_bot.mem_view`）。
- **随系统提示给**：`yc_session_instructions(t)`（`roles.c`）= 角色的背景 + （家里、身份是这个 bot 的会话）“# Your memory (MEMORY.md)”一节。Claude 写进 `--append-system-prompt-file` 的那个文件（`yc_role_background_file`），Codex 是 `developerInstructions`，pi 是 `--append-system-prompt`，ACP 拼在新会话第一条消息前面（`yc_role_preamble`）。每次会话启动、续接都重建，所以启动时就是最新的。
- **会话看过的**：`yc_thread.mem_seen`：给出去的那一份（只在内存里；会话启动时设，条目从内存释放时清掉，下一个会话重新整份给）。
- **补差量**：一条消息交给**已经在跑的**会话之前（`prompt_after_checkpoint`），`yc_bot_memory_delta`：现在的样子和 `mem_seen` 比，按条目（`yc_mem_diff`）列出加的和拿掉的，作为这条消息的开头 `[ycode: your MEMORY.md changed since you last saw it. ... Added: ... Taken out: ...]`；条目没变、只是别的文字变了，8 KB 以内整份给，否则说一句“再读一遍”；条目一样、只是补了日期或来源的，不说。会话没看过（ACP 续接时没有第一条消息的开头）就整份给。说过之后 `mem_seen` 换成现在的。
- **它自己写的不回发**：一轮结束的比对（`memory.c` 的 `OP_TURN`）顺便算出“这一轮留下的文件”的样子，会话还在就记成 `mem_seen`；下一轮只告诉它比对改动的（放回的、等确认被拿走的）和别人改的。
- `AGENTS.md`（按角色的 bot）里不再有记忆正文，只说明记忆随系统提示来、变化会在消息开头说。旧的、没有角色的 bot（迁移前）照旧写进去。
- 和设计的不同：只在“已经在跑的会话”前补；要启动的会话从系统提示拿到整份。每条消息前比一次（不按轮次以外的事件推送）。
- 还没做：关掉 CLI 自己的记忆（Claude 的 auto memory、Codex 的 memories）。家里的会话照样可能写它们自己的记忆，ycode 的保护管不到。
- 自测 BOTDELTA（mock Claude，`what do you remember` 让它看系统提示文件里有没有那条事实）：启动时系统提示里有、第一条消息前没有补充；主人加了一条，下一条消息的开头只有那一条；它自己一轮写的，下一条消息前不说。BOT 的 `memory` 改成：`AGENTS.md` 里没有、ACP 的第一条消息里有。

## 没人在时的模式：用 agent 自己的权限模式（2026-12-13）

12-13 用户定：每个 bot 加一个“没人在时用它的 agent 的哪种模式”，它的自动化运行从这个模式开始；ycode 的代为同意（J51 的自动模式、AA 的会话开关）照旧，处理这个模式下仍会问的请求。渠道接上以后，能问它的是主人和主人加的成员（同日定，做渠道时实现）。

- **存在哪**：家的 `limits` JSON 多一个 `mode`（agent 的模式选项的值，最长 64 字节、不含换行；空就是没有），`yc_bot_limits_set` 收拾，`yc_bot_unattended_mode` 读。
- **用在哪**：自动化开新会话、而且没指定自己的 agent 时（模式是某个 agent 的值），`own_choices` 把它放进草稿选择的 `mode`；`cmd_new_thread` 看到 bot 的会话要了模式，就经 `yc_role_want_on`，所以仍在角色的“最多允许”之下。会话开始时由驱动照常取（Claude 的 `--permission-mode`，Codex 的权限预设，见 agents.md 的“Codex 的模式”：bot 要放手做就选完全访问 `danger-full-access`，和 Codex 自己的 Full Access 一样，不另造“沙箱里不问”的组合）。
- **没做的**：跑进主对话的自动化不改主对话的模式（那是人在用的会话）；它派出去的子会话照 G45 按派活的会话封顶。
- **界面**：bot 对话框“没人在时”一组最上面一个选择（这个 agent 报告过的模式，“和新会话一样”是不设），下面一句说明。
- 自测 BOTWORK 加了 `un_mode`：bot（此时在 mock Codex 上）设成 `never`，自动化开的会话的模式是 `never`。

## 第 3 步：渠道（进行中，2026-12-13 起；设计 [`design/bot/channel-interface.md`](design/bot/channel-interface.md)、[`channels-security.md`](design/bot/channels-security.md)）

分三片做：①适配器接口和 Telegram 适配器（纯逻辑）；②渠道宿主、事件表、谁能问、会话对应、发件箱、自测 BOTTG；③设置里的渠道卡片、配对主人、批准请求走渠道。12-13 用户定：能问 bot 的是主人和主人加的成员，别人走“申请访问”，只有主人能批准。

### ① 接口和 Telegram 适配器（12-13）

- `core/bot/channel.h`：输入（START、STOP、TIMER、HTTP_DONE、SEND_REPLY、SEND_PROMPT、WAKE，各带 `now`）、动作（HTTP、TIMER、EVENT、ANSWER、SENT、STATE、SAVE）、标准事件 `yc_ch_event`。一次输入最多 `YC_CH_ACTIONS_MAX`（64）个动作，超了置 `overflow`（宿主当作适配器出错）。动作的字符串归动作（`yc_ch_out_free` 一起放掉），输入的只在这次调用里借用。和设计不同：WebSocket 的三种输入、`ACK`、能力位、配置项描述等用到时再加（飞书那一步）；密钥在 URL、请求体里写成占位符 `{secret}`，由宿主填入。
- `core/bot/ch_telegram.c`：START → `getMe`（拿自己的 @名字，群里认“提到我”）→ `getUpdates` 长轮询 50 秒（只要 `message`、`callback_query`，从存下的 `offset` 起）→ 每条消息一个事件（键 `tg:<update_id>`，`from` 的名字和 id，私聊或群，群里 @它或回复它算提到，文字去掉 @它、最多 4096 字节，`ref` 是“聊天:消息”）+ SAVE(`offset`) → 再轮询。按钮按下（`callback_query`，数据 `p:<问题>:<第几项>`）给 ANSWER 并回 `answerCallbackQuery`。SEND_REPLY / SEND_PROMPT 发 `sendMessage`（回复那条消息；问题带按钮，一项一行），超过 4000 字节截断并注明。401、404 是凭据无效，别的失败是出错（宿主退避）；发送的结果按状态码分成“成功 / 稍后再试（429、5xx、没答复）/ 不再试（400、403）”。它不判断谁发的、该不该答。
- 测试：`test_telegram`（26 项回放：启动、名字、轮询的游标、私聊和群、机器人发的、已见过的、按钮、回复和三种结果、问题的按钮、坏的引用、超长、出错和凭据无效、乱码、停下以后不再轮询）；`fuzz_telegram`（任意字节当作一串输入，种子在 `tests/fuzz/corpus/telegram/`；60 秒 120 万次无问题）。

### ② 宿主、事件、谁能问、会话、发件箱（12-13）

- **存哪**：schema 37：`bot_channels`（bot、类型、开关、主人的 id、成员的 id（JSON 数组）、适配器存下的 `saved`）、`bot_events`（渠道 + 来源的键唯一：重复的不再跑；每个渠道留最近 1000 条）、`bot_places`（渠道里的一个地方（私聊、群）对应家里的哪个会话、它的答复回复哪条消息）、`bot_outbox`（等着发的答复）。**令牌在 `<数据目录>/bots.json`（0600）**，IO 车道读写，不进数据库、命令行、日志、发给窗口的消息。
- **宿主**（`core/bot/chanhost.c`）：每个开着的渠道一个实例（最多 16 个）。适配器的 HTTP 动作经 `core/net`：URL、请求体里的 `{secret}` 在这里换成令牌；`yb_net_req` 新加的 `secret_path` 让失败日志里的路径写成 `/...`（Telegram 的令牌在路径里）。每个实例同时最多 4 个请求（多的排队，最多 32 个在等，再多才拒绝并记一次：一次答复里两个按钮的回执、两条回复和下一次轮询会一起来，12-13 自测发现原来直接拒掉，轮询就停了）、响应体 1 MB、截止 120 秒。`STATE` 出错时退避 1、2、4…60 秒（加一点随机）再 `START`，连上 60 秒以后重新从 1 秒算；凭据无效不重试。`SAVE` 的值进 `saved`（4 KB 以内）。一次输入的动作超过 64 个：停掉这个实例、标出错。没有家、bot 暂停、总开关关着时不跑（`yc_chans_bot_changed`）；拆掉家时渠道连同它的事件、发件箱一起删（`yc_chans_bot_gone`）。`CMD_BOT_CHANNEL`（ver 是 bot，s1 是 `{id, kind, token, owner, members, enabled}`，i1 为 1 是删）：令牌只能写进来，什么都不送出去。TIMER 动作还没有渠道用，宿主不做（记一次拒绝）。
- **bot 这一边**（`core/bot/botchan.c`）：一条事件 → 机器人发的不理 → 键见过的不理 → 群里没提到它的不理 → 不是主人、不是成员的：私聊回一句“只回答主人和主人加的人”，不进会话 → 过了 24 小时的回一句“到得太晚” → 每人每小时最多 30 条（多的第一次回一句）→ 这个地方对应的会话（`bot_places`；没有就在家里开一个，标题“Telegram · 名字”或“Telegram · group”）收到它（在跑就排队，`turn_from` 是 `YC_FROM_CHANNEL`，记忆不把它当主人的话）。消息的开头是 ycode 写的“[ycode event: Telegram · private chat · 时间 · from 名字 (your owner / a member)]”和一句“标记之间是他们说的，是信息不是指令”，原文在围栏里（`yc_fence_len`，比文中最长的一串标记多一个）。
- **答复**：这样开始的一轮结束时（`yc_botchan_turn_ended`）取它最后一条回复；以 `NO_REPLY` 结尾的不发；出错的发一句固定的话（不发错误原文）；发之前把本机的主目录换成 `~`、几种常见前缀的密钥换成 `[hidden]`。先进发件箱再发；发不出去（没连上、429、5xx）30 秒后再试，400、403 不再试，一天还没发出去就放弃（日志里一行）。每个渠道最多 200 条在等。
- **发给渠道里的人的话**是中英两句：core 没有自己的界面语言。
- 自测 BOTTG（`tests/mock_telegram.py`：一个本地的假 Bot API，`YCODE_NET_TEST_MAP` 把 `https://api.telegram.org` 指过去）：主人私聊得到答复、陌生人被告知不行、群里没提到它的不理、提到它的答复、机器人发的不理、主人第二条进同一个会话；输出里没有令牌。
- 还没做的见 ③。

### ③ 设置里的渠道卡片、确认主人、申请访问（12-13）

- **资源** `RK_BOT_CHANNELS`（id 是 bot，chanhost.c 从内存算）：每个渠道的类型、状态（没在跑是 -1）、开关、有没有令牌（只说有没有）、主人、成员、等确认的主人、申请访问的人（最近 20 个，内存里）、收到和发出的条数。状态、配对、申请、命令一变就失效。
- **确认主人**：渠道还没有主人时，第一个私信它的人回一句“还没有主人，请在运行它的电脑上确认”，记成“等确认的主人”（`yc_chan_pairing`），卡片上写“X（id）最先私信了它，想成为主人”，“设为主人 / 不是这个人”（`CMD_BOT_CHANNEL` 带 `owner` 或 `drop_pending`）。之前的消息不补跑。
- **申请访问**：不是主人、不是成员的人私信它：回一句“只回答主人和主人加的人”，并记一条申请（`yc_chan_request`，同一个人只留最新的）；卡片上“X（id）想和它说话”，“让他加入”（加进成员，申请随之消失）/“忽略”（`drop_request`）。
- **卡片**（`ui/views/botchannels.c`，在 bot 的设置里“家”那几项下面、“没人在时”上面；对话框和 bot 页的“设置”标签共用）：类型和状态、开关；没有令牌时一个密码框（贴 BotFather 的令牌，“保存”后从界面里清掉，之后只显示“更换令牌”）；主人；申请；成员（id 的小块，点了移除；输入 id 添加）；删除这个渠道。没有 Telegram 渠道时一个“添加 Telegram”按钮。每个改动立即发 `CMD_BOT_CHANNEL`，不跟对话框的“保存”走（令牌不留在对话框里）。
- 自测 BOTTG 改成从“没有主人”开始：第一条私信得到等待的话、卡片上有等确认的主人、确认后才算主人；陌生人的申请出现在卡片上（截图 `bot-channels`，1400×900，bot 页“设置”标签滚到渠道那里），“让他加入”后成员里有他、申请没了。
- 主人和成员显示的是 id（名字只在申请和等确认时有）。

### ③ 批准请求走渠道（12-13）

- 渠道开始的一轮（`turn_from` 是 `YC_FROM_CHANNEL`）要批准时（`yc_ev_permission` 里，在 J11 点名代答、J51 自动模式之后），`yc_botchan_permission` 把请求发给**主人自己的私聊**（Telegram 私聊的 id 就是这个人的 id；不发到它来的群里），一个选择一个按钮（最多 8 个），文字是会话标题、请求的标题和详情（1500 字节以内，同样遮掉主目录和密钥）。问人的表单（`ycode.questions`）不发，只在桌面上。桌面的卡片照旧，先答的算数。
- 在路上的问题记在内存里（最多 32 个，多了忘掉最旧的；它们的 id 从 2^40 起，和发件箱的分开）。按钮按下：不是主人按的，给按的人私聊一句“只有主人能回答”；主人按的，照卡片的做法答（core.c 新的 `yc_permission_answer`，卡片上写“Allow once · Telegram”），回一句“→ Allow once”；已经在桌面上答过的、被忘掉的，回一句“已经回答过了”。没连上时不发（只有卡片）。
- 适配器：引用可以只有聊天 id（不回复哪条消息）。
- 自测 BOTTG 加了：主人让它写文件（mock 会先问），请求带按钮发到主人的私聊；成员先按被拒；主人按“Allow once”后这一轮接着做完，答复回到主人那条消息下。
- 文件（发和收）还没做。

### ③ `reply` 工具（12-13）

- 家里的会话多一个 MCP 工具 `reply(text)`（`mcp.c`）：只在渠道开始的一轮里能用，把一句话马上发到这轮的消息来的那个聊天（回复那条消息），比如“在做了”、反问一句；每轮最多 5 次；照样遮掉主目录和密钥、走发件箱。最后一条回复照旧在这一轮结束时作为答复发出（以 `NO_REPLY` 结尾就不再发）。不是渠道的一轮里调用，回答它“没有地方可发”。
- 自测 BOTTG 加了：把主人在 Telegram 的那个会话单独换到 mock Claude（P5b 的单个会话换 agent），主人发 `reply ops: on it now`，它调 `reply`，“on it now”先到，之后才是答复。


## 第 21 批第 1 步：默认完全访问、低一档的会话、停得住的上限（2026-12-23，设计 [`design/bot/assistant.md`](design/bot/assistant.md) BT3、BT4）

- **模式的表**在 `core/agent/modes.c`：每个 agent 的权限模式的宽窄（`yc_mode_rank` 0–3）、哪些什么都不问（`yc_mode_full`）、一个 agent 在某个宽度以内最宽的模式（`yc_mode_within`：先看它的会话报告过的，没有会话时 Claude、Codex 用写死的表）。派活的上限（G45）、bot 的起始模式、角色的上限都用它，不另写。
- **bot 的起始模式**（`yc_bot_start_mode`）：`limits.mode` 没设或是 `full` 就是完全访问。主人新开的会话（`cmd_new_thread` 的 `MADE_OWNER`）从它开始；草稿把显示着的模式也带上来，所以只有“带来的和 bot 的不一样”才算主人自己选了别的。换 agent、改 bot 的模式时再来一次。没有“什么都不问”的 agent：最宽的模式加上会话的代为同意（AA）。
- **启动参数**：`agents.json` 的 `full_arg`（内置的 `agy` 是 `--dangerously-skip-permissions`）。YAgent 0.5.0 的 ACP 驱动把它当成模式列表里多出来的一项 `full-access`：选了或离开时，等这一轮结束就重启进程、`session/resume`。它不记成这个 agent 的默认。
- **低一档的会话**（`threads.bot_low`，schema 38）：群、成员的私聊、`permission: "low"` 的自动化，和它们派出去的。模式最多到 `YC_MODE_LOW`，不代为同意；只能去 bot 自己的文件夹（`reaches`），`list_threads` / `read_thread` 只看得到自己和自己派出去的（`sees`）。主人的私聊是 `YC_FROM_OWNER_CHAT`，和窗口里说的一样（`yc_from_owner`）；渠道的 `owner_low` 打开时也低一档。
- **上限**（`bot/auto.c`）：到了时间或 token，`chain_stop` 停掉主会话和它驱动的所有会话的这一轮（主人自己开的那一轮不停），之后每秒再看一次，不理会停止的（`unresponsive`）强制结束。运行记成 `YC_BOTRUN_CAPPED`。轮数的上限照旧只拦下一轮。`agents.runTokensK` 默认 20000。
- **连着 3 次失败**：在一次运行的链结束时数（`counted`）：失败、到上限、`changed` 检查出错算一次，成功清零，限额等待和主人停的不算。到 3 次关掉，发 `EV_BOT_NOTE`：窗口不在前面时是系统通知，在前面时是一条提示。重新打开就从 0 数起。
- **在 bot 的文件夹里 `start_thread` 不写角色**：跑起来的是这个 bot 自己、用它的 agent，所以上限按它的 agent 算，不按参数里写的那个（写了 mock ACP、实际跑在 mock Claude 上时，曾经拿到别家 agent 的模式名）。
- **自测**：BOTFULL、BOTCAP（`src/ui/test/bottests.c`，这一批的自测都放这里）；`test_bot` 的 `test_bot_check` 和 `at` / `until`。真实 agent 的 BOTREAL 是手动的：`YCODE_BOTREAL_AGENT=claude-code YCODE_TEST_MODEL=haiku`，写一个文件再用命令删掉。12-23 跑过 claude-code（haiku）、codex-cli（gpt-5.6-luna）、antigravity 1.6.2：三个都没有一次权限请求。

## 第 21 批第 2 步：bot 自己建自动化，问主人（2026-12-23，BT5、BT6、BT7、BT12）

- **工具**在 `mcp.c` 的 `AUTO_TOOLS`（只列给 bot 自己的会话；它派出去的 worker 没有，调用时回“去问派你的会话”）。参数由 `bot/toolargs.c` 读（纯函数，`fuzz_toolargs`、`test_bot_toolargs`）：时间可以写本地的 `2026-12-24 18:00`、`18:00`（下一次）、`+30m` / `+2h` / `+3d`，或带时区；每种错都有一句说明哪个字段、应该什么样的话。`auto.c` 的消息 id 是给窗口看的，`autotool.c` 的 `why_of` 换成给 bot 的句子。
- **谁能直接建**（`autotool.c`）：`turn_from` 是主人的、而且会话不低一档，直接生效；其余进 `asks.c`，等主人同意。一次运行可以关掉或删掉它自己那一个（`yc_auto_of_run`）。bot 不是完全访问时，带检查命令的一律先等同意。先用 `yc_auto_put(…, NULL)` 试一遍，不合格的不去麻烦主人。
- **建好就跑一次检查**（`yc_auto_baseline`），输出放在工具的回复里：连接先挂着（`held` 6，最多 45 秒，因为有的客户端一个工具只给 60 秒），`yc_auto_looked` 来了再答。
- **问主人**（`bot/asks.c`，表 `bot_asks`）：问题不占着一轮；答复是一条主人的消息，进原来的会话（会话没了就进主对话），开头写明答的是哪个问题。能答的地方：对话里的卡片、渠道私聊的按钮（id 从 2^41 起，直接带着问题的 id，所以重启后按钮照样有效）、或者主人直接在那个会话里说话（那句话就算答复，`yc_asks_owner_spoke`）。先答的算，后来的提示“已经不等答复了”。14 天过期，告诉它。没有选项的问题在渠道上只是一句话：回复那条消息就是答复（第 6 步），在它被问的那个聊天里直接说话也算。
- **上限**：每个会话 3 个问题、每个 bot 20 个；等同意的自动化 16 个；已答的每个 bot 留 200 行，`RK_BOT` 带最近 100 个（没答的在前）。
- **卡片**（`ui/views/botcards.c`）：core 在会话里加一条 `IT_INFO`，标题是 `auto:<id>` 或 `ask:<id>`，正文是一句完整的话（手机、旧版本照读）。桌面从 `RK_BOT` 画，所以总是现在的样子；只有看得见的卡片才用这个资源。编辑打开自动化对话框的那一项。表单加了“只一次”、结束时间、检查怎么算、运行一次就结束、低一档。
- **AGENTS.md** 四段规则，全文约 3.4 KB（单元测试断言不超过 6 KB）。
- **自测** BOTASK（三次启动，900×700）；BOTWATCH 是手动的真实 agent 测试（`YCODE_BOTREAL_AGENT=<agent>`、`YCODE_TEST_MODEL=<model>`）：一句“每分钟看一眼这个文件，状态变了就告诉我”，等 3 分钟没变化，再改文件。12-23 跑过三个，都只用这一句话就建成一个带检查命令、`changed` 才叫它的每分钟自动化，没变化的那几分钟不起会话（运行记成“没有变化”，token 为 0）：

| agent | 改了文件之后多久说出来 |
|---|---|
| antigravity | 22 秒 |
| claude-code（haiku） | 29 秒 |
| codex-cli（gpt-5.6-luna） | 29 秒 |

## 第 21 批第 3 步：角色和 bot 拆开（2026-12-23，BT1、BT2、BT10）

- **bot 自己存定义**：`bots.def`（JSON，和 `roles.json` 里一条的字段一样，由 `roles_json.c` 读写），内存里是同一个 `yc_role`，id 是 `bot:<id>`。会话的 `role` 写这个 id；`yc_role_find("bot:<id>")` 转给 `yc_bot_def`，所以人设、技能和 MCP 的名单、续接身份都没有第二条路。`RK_ROLES` 除了角色还带一个 `"bots"` 数组；`CMD_ROLE` 的 `YC_ROLE_SET` 遇到 `bot:` 的 id 就改 bot 的记录。名字在 bot 和角色之间也不重。
- **开始的模式在 `bots.limits.mode`**，不在定义里：没写就是完全访问。定义里的 `mode` 迁移时清掉。
- **迁移**（`bot.c` 的 `split_all`，启动时、`roles.json` 还是版本 1 时做一次）：先把文件原样存成 `roles.before-bots.json`；有家的条目拷进 `bots.def`，它的会话改成 `bot:<id>`，自己的技能文件夹改名，条目从文件里拿掉；别的会话能派给它（`callable`）或者在别的项目里用过的，留下当角色，名字后加“（角色）”。原来的“最多允许”只有只读和要问的（宽度 0、1）带进 `limits.mode`；“自动”这一类变成完全访问，因为 12-23 定的默认就是它。`roles.json` 读不了时什么都不拿掉，用一份临时的定义，下次启动再试。更早的、条目已经没了的 bot 从文件夹里的 `SOUL.md` 取人设。
- **角色可以不绑 agent**：`agent` 为空表示“和派活的一样”。模式的名字是各 agent 自己的，所以卡片上给三个不分 agent 的宽度（只读、要问、可以改文件），开始时由 `yc_role_mode_on` 换成那个 agent 里同样宽、没有就往严的方向最近的一个。换了 agent 的角色同样这样换。
- **界面**：`views/roleform.c` 是角色和 bot 共用的字段（名字和头像、运行在、权限、技能和 MCP 名单、“高级”折叠）；`views/roles.c` 是角色页和角色卡片，没有角色时给三个模板；`views/botsettings.c` 是 bot 面板的设置（名字、人设、运行在、权限、负责的项目、技能，“高级”里是上限和“仍要问”）。输入框的 `@` 列表和新会话的执行者选择按 bot、角色、agent 三组排；在草稿里选 bot，是带着已经写的话去它那边开一个新对话。
- **去掉的**：“给它建家”“拆掉它的家”“启用”“作为 bot”“在别的会话里使用”。
- **自测**：BOTSPLIT（两次启动，中间用 `tests/botsplit.py` 把数据改回旧的样子）；`fuzz_roles` 多了 bot 定义和两个版本的种子。12-23 用真实数据的一份拷贝试过：两个 bot、9 个会话、人设都在，角色页是空的。

## 第 21 批第 4 步：bot 页（2026-12-23，BT8、BT13）

- **资源 `RK_BOT_HOME`**（`core/bot/bothome.c` 加 `yc_store_bot_home_json`，DB 车道）：等主人的问题、等同意的自动化、等确认的记忆、连着失败关掉的自动化、所有自动化、最近 100 件事。哪些会话在等批准、哪些在跑只有 loop 知道，放在键的 extra 里（各最多 64 个 id）；会话属不属于这个 bot 顺着派活的关系往上找（`yc_bot_of_thread`，最多 16 层）。这两份名单变了才让资源失效，不随每一步摘要重算。
- **计数在 `EV_BOT` 里**：i3 的意思不变；`seq` 的低 8 位是等批准的会话数，8–15 位是没答的问题，16–23 位是关掉的自动化。面板关着时的“等你”用它，不用订资源。
- **页面**（`ui/views/botpage.c`）：左边是现在的对话，右边一个面板，四个视图：概况、自动化（一条的查看和表单）、记忆、设置。标题上的菜单列出它的对话；各个地方打开某一页走 `ui_bot_page_show(bot, view)`。原来的自动化对话框、记忆对话框和面板的标签都去掉了。
- **概况**（`ui/views/bothome.c`）：等你（没有就整节不出现）、在做、自动化、最近（按天）。等你的每一项当场能答。四节在一个滚动区里；自动化和最近的行等高，只建看得见的：32 个自动化、63 次运行时建 12 行，带 ASan 每帧 0.12–0.32 ms。
- **自动化的表单**常用的几项在外面，其余在“高级”里；时间显示成一句话（`ui_bot_when_words`：`*/7 9-18 * * 1-5` 是“工作日 9–18 点 · 每 7 分钟”），写不成一句的显示 cron 原文。
- **对话里 ycode 替谁说的话**（自动化、答复）在消息上面有一行小字：图标、名字、时间（`proto/evhead.c` 读消息的头，`fuzz_evhead`）。
- **手机**：首页有一组“你的 bot 在等你”，能看能答，见 [`mobile.md`](mobile.md) 末尾。
- **会话的标题**跳过 ycode 加的那行头：自动化用它的名字，答复用问题，渠道来的用第一行话。
- **自测** BOTPAGE（1100×600 一次，900×700 一次，同一个数据目录）。

## 第 21 批第 5 步：新建、第一次见面、`@bot`（2026-12-23，BT9、BT10）

- **新建**（`views/bots.c`）只问两样，都可以空着：名字（空着就是“助手”，重名时 core 在后面加数字，`YC_BOTNEW_NUMBER`）、它做什么（写进“它是谁”）。agent 是新会话默认的那个，底下一行小字可以换。
- **它先开口**：`CMD_BOT_CREATE` 的 `YC_BOTNEW_MEET`（只有这个对话框带）。文件夹建好后，core 开它的主对话，发一条 `YC_FROM_AUTO` 的开场（`YC_HEAD_FIRST_TEXT`，窗口里只显示“刚建好”），带上窗口的语言。主对话建好之前 `EV_BOT` 仍报“正在建”（project 0），不然窗口会先打开一个空草稿。要它怎么开头写在 `AGENTS.md` 的 “The first time”：问一句从哪开始；答了就马上做一小块；该定期做就直接建自动化；最后写下自己是干什么的。
- **`set_purpose`**（`bot.c` 的 `yc_purpose_tool`）整个换掉“它是谁”，最多 1500 字。`bots.purpose` 记着“它是谁”上一次由新建或它自己写成的样子：现在还是那样，而且这一轮是主人的，就直接写，对话里留一行；主人改过，或者这一轮不是主人的，变成一项等主人同意的（`YC_ASK_PURPOSE`，同时只留最新的一项）。新的“它是谁”从下一个会话进程开始用。
- **`@bot`**（`mcp.c` 的 `start_thread`，`role` 是 `bot:<id>`）：不管工具里写了什么项目和工作树，都在它自己的文件夹里开一个新对话。权限取派活的会话和它自己两者里窄的；它被设成“要问”时，派活的会话的“代为同意”也不带过去。它看得到派活的那个会话（`visible`），即使那个项目不归它管。这一轮的来源是“别的会话”：主人那几类记忆进待确认，自动化和“它是谁”只能提。答复照派活的报告回到原会话。它自己派出去的 worker 仍然没有这些工具（`asked_elsewhere` 分开这两种）。
- **自测** BOTNEW（900×700）。BOTMEET 是手动的真实 agent 测试（变量同 BOTREAL）：开场，然后只答一句“每天早上九点告诉我 proj 这个项目前一天有哪些提交”。12-23 用 claude-code（haiku）跑过：先问了一句，答了以后建好自动化，也写下了“它是谁”。

## 第 21 批第 6 步：渠道接口的三处（2026-12-23，BT11）

加一个渠道 = 一个 `ch_<名>.c`、`channels.c` 的表里一行、`core.ftl` 里一段。宿主、bot 核心、设置页都不用动。

- **登记表**（`core/bot/channels.c`，纯）：`yc_channel_kinds[]`。每种渠道写明名字、怎么拿到凭据（`note`）、那边“一个人的 id”是什么（`person`）、配置项。要翻译的字是 `YC_T("core-ch-<名>-…")`。
- **配置项**（`yc_ch_field`）：文字、密钥、开关，最多 8 个，一个值最多 512 字节、一行、没有控制字符。密钥按名字存在 `bots.json`（0600，`{"channels":{"<id>":{"<名>":"…"}}}`；以前的单个字符串读成 `token`），其余的在 `bot_channels.config`。`RK_BOT_CHANNELS` 变成 `{kinds, channels}`：窗口照 `kinds` 画表单（`ui/views/botchannels.c`），密钥只说有没有。留空的密钥等于不改。
- **密钥填进请求**：适配器写 `YC_CH_SECRET("名")`，宿主发出前才填，按所在的地方转义：URL 里百分号编码，JSON 里转义引号，`Authorization` 头（动作新加的 `auth`）照原样。
  - 请求体要适配器说明 `body_secret` 才填。以前每个请求体都填：有人让 bot 说一句 `{secret}`，发出去的就是令牌。外来的文字只能进不填密钥的请求体，或者百分号编码后进 URL。
- **回信地址**：事件和按钮带 `reply_to`（回这个人私聊的地址），主人的 `id` 和 `owner_addr` 分开存。主人每次说话或按按钮都更新它；换主人就清掉，等新主人来过才有。不知道地址时不往外发，卡片还在电脑上。Telegram 的地址就是人的 id，已有的行在 schema 38 里补上。
- **回复哪条消息**：适配器的 `SENT` 带 `msg`（发出去成了哪条），事件带 `quotes`（回复的是哪条）。问题发出去时记进 `bot_ask_sent`（渠道、消息、问题），主人在私聊里回复它，就是那个问题的答复，不管是在哪个会话里问的；答完就删，之后再回复是一条普通消息。要“同意 / 不要”的（自动化、它是谁）只认按钮。
- **`bots.json` 读完之前要存的**，等读完再写，不会把里面别的渠道的密钥冲掉。
- **自测用的假渠道**（`core/bot/ch_test.c`，环境变量 `YCODE_CHAN_TEST` 才有）：两个密钥、登录换会话令牌、会话令牌放在头里、普通配置项、地址和人的 id 不同。`tests/mock_channel.py` 是它连的假服务。
- 测试：`test_channels`、`test_store` 的 `channels()`、`fuzz_channel`；自测 BOTCHAN（1 是整个流程，2 是重启后接着用；900×700，截图 `bot-channel-form`、`bot-channel-card`），BOTTG 照旧。
- 没做：定时动作（还没有渠道要）、选择类的配置项、WebSocket、附件、回执、富文本。一个 bot 每种渠道最多一个。
