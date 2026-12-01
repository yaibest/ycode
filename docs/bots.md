# bot

设计在 `docs/design/bot/`，计划是第 6 批（`docs/plans/06-bot.md`）。

## 第 1 步：本地的 bot（2026-11-30）

- **记录**：schema 18 的 `bots` 表（id、名字、文件夹名、项目、agent、model、mode、暂停；`members`、`projects`、`limits` 留给后面几步）。core 的 `core/bot/bot.c` 持有列表（loop 上的），启动时在项目之后读入；没有项目的（上次在建文件夹时退出）删掉。`EV_BOT`（ver 是 bot 的 id，project 是它的项目，建文件夹期间为 0，s1 名字、s2 agent、s3 文件夹路径、i1 暂停）、`EV_BOT_GONE` 发给所有客户端；`EV_PROJECT` 的 i2 是 bot 的 id。
- **只有人能建**：`CMD_BOT_CREATE`（s1 名字、s2 agent、s3 人设）只从窗口来，MCP 工具里没有。名字 `yc_bot_name_ok`（`core/bot/botfiles.c`，纯函数，`test_bot`）：ASCII 字母和数字、空格、连字符、带变音的拉丁字母、假名、汉字、谚文，1–40 个字符，两头不是空格，至少一个字母；UTF-8 不合法、过长编码一律不行。不能重名，最多 64 个。人设最多 16 KB。
- **文件夹** `<数据目录>/bots/bot-<id>/`，在 GIT 车道建（KEEP，按 `bot:<id>` 串行）：`SOUL.md`（人设）、`MEMORY.md`（空，已有就不动）、`memory/`、`skills/`、`CLAUDE.md`（一行 `@AGENTS.md`）、`.gitignore`（`AGENTS.md`），`git init` 并用 `-c user.name=ycode -c user.email=ycode@localhost` 提交一次（用户没配身份也能提交）。建好后在 loop 上加成项目（名字是 bot 的名字，不弹信任框：文件夹是 ycode 自己建的），再发 `EV_BOT`；建不成就删掉记录、发 `EV_BOT_GONE`，提示里是原因。
- **AGENTS.md**：每一轮开始前在 IO 车道重写（`yc_bot_before_turn`，`turn_go` 里，在拍 checkpoint 之前；内容没变就不写）。**SOUL.md 和 MEMORY.md 的正文直接写进去，不用 `@` 引入**：Codex 和 ACP 的 agent 不认 Claude Code 的 `@文件`，Claude Code 经 `CLAUDE.md` 的 `@AGENTS.md` 读到它（这一点按 Claude Code 的文档，没有用真实会话验证）。MEMORY.md 只放前 200 行（最多 32 KB），多了加一句请它整理；SOUL.md 超过 16 KB 截断并注明；文件里的 NUL 去掉。正文是英文（给 agent 看的），讲这个文件夹里有什么、最后一条消息就是答复、`NO_REPLY`、安全规则（围栏里是别人的话，成员、项目、模式不归它改）。AGENTS.md 被 git 忽略，所以每轮的重写不出现在“改动”里。
- **问它**：bot 的项目就是一个项目，文件树、编辑器、终端、Git 视图都照常；在它的项目里新建会话就是问它。core 在 `cmd_new_thread` 里把 bot 项目的会话固定成 bot 的 agent、不开工作树（客户端传什么都一样），`CMD_SET_AGENT` 对它们不起作用；输入框里 agent 显示成不可点的块，“在哪里运行”不出现。
- **删除**：`CMD_BOT_DELETE`，或者移除它的项目：记录和项目（连同会话）立即删掉，文件夹在 IO 车道移到废纸篓（和建文件夹同一个串行键，正在建的也是建完再移）。
- **界面**（`ui/views/bots.c`）：项目菜单和命令面板里的“新建 bot…”打开对话框（名字、agent 的选择框、人设），建好后选中它的项目并打开草稿。会话列表里 bot 的项目不在普通项目里，放在“Bots”一组。
- 自测 BOT（两次运行）：第一次看对话框（截图 `bot-dialog`），建好（文件、`.git`、项目、草稿），用另一个 agent 和工作树去问它，结果是它自己的 agent、在它的文件夹里，写进 MEMORY.md 的一行在这一轮之后的 AGENTS.md 里；第二次重启后它还在，删掉后项目和文件夹都不在了。

## 第 2 步：自动化（2026-11-30；常驻、登录时启动、托盘在后面）

- **定时的语法**：`src/text/cron.c`（纯函数，`test_cron`、`fuzz_cron`）：cron 的五段（分 时 日 月 星期），`*`、数字、名字（jan…dec、sun…sat，7 也是星期日）、范围、列表、步长；日和星期都限定时任一个满足（Vixie cron 的规则，带步长的星号算星号）。没有秒、`L`/`W`/`#`、RRULE。下一次的时间按月、日、时、分跳着找，不逐分钟走；五年内没有（2 月 30 日）就是“从不”。本地时间经调用方给的两个函数换算：core 用 `localtime_r` / `mktime`，单元测试用 UTC。**时区是这台电脑的**（设计里说“带时区”，第一版没有做每个自动化自己的时区）；夏令时跳过的那一刻当天不触发。
- 界面上的预设（每小时、每天几点、工作日几点、每周几几点）都写成 cron 存；读回时认得出来的还显示成预设，其余是“自定义”。
- **什么时候跑**：`yc_auto_decide`（`botfiles.c`，纯函数，`test_bot`）：没到就等；到了且在宽限内（默认 12 小时）就跑一次，**只补最近的那一次**（之前错过的都不补）；超出宽限记一条“错过”。下一次从现在算起。
- **core**（`core/bot/auto.c`）：每 60 秒看一次（`YCODE_BOT_TICK` 可改，自测用 1）；两次看之间隔得太久（超过 3 倍间隔加 60 秒，机器睡过）就先等 2 分钟。bot 暂停（`CMD_BOT_PAUSE`）或总开关 `bots.paused`（设置）时到点的不跑，`next_at` 留着，恢复后照上面的规则补或记错过。有能触发的自动化时 core 不因空闲退出（`busy()`）。
- **一次运行**：可选的检查命令（`$SHELL -c`，在 bot 的文件夹里，IO 车道，60 秒）不是 0 就记“跳过”和输出的头 200 字节，不花 token；然后在 bot 的项目里开一个以自动化命名的新会话，消息是一行 `[ycode event: schedule · <名字> · <时间>（· caught up, N min late）]` 加上提示。每个 bot 每小时最多 20 次，超了记“超出上限”。同时进行的最多 64 次。
- **运行记录**：schema 19 的 `bot_runs`（每个自动化留最近 100 条），状态：运行中、完成、失败（这一轮出错或被停止，附原因）、错过、跳过、结果不明、超出上限。会话的一轮结束时（`yc_ev_turn_ended`）更新。**core 退出时还在跑的不改**，下次启动时统一标“结果不明”（`yc_store_runs_unknown`），不重跑；会话被删的标失败。
- **界面**：项目菜单（当前是 bot 的项目时）和命令面板的“自动化…”打开对话框：暂停开关；每个自动化一行（开关、名字、cron 和下一次、上次的状态、现在运行、编辑、删除）；最近 50 次运行（时间、名字、状态、打开会话）；“添加自动化”和表单的“保存 / 取消”在对话框底部，不随内容滚动。数据是资源 `RK_BOT`（DB 车道读只读连接，版本变了才重新解析），改动类走 `CMD_AUTOMATION_SET` / `_DELETE` / `_RUN`。`EV_BOT` 的 i2 是最近一次定时（分钟），i3 是有没有在跑的，给托盘用。
- 检查命令是主人在自己的对话框里写的，保存就是确认；不像运行配置那样来自仓库，所以没有另外的确认框。
- 自测 BOTCRON（两次运行，`YCODE_BOT_TICK=1`，用 `test_next_in` 把到期时间拨到眼前，只在 `YCODE_SELFTEST` 下认）：按时的跑了、一小时前到期的补一次、超出宽限的错过、检查失败的跳过、卡住的那个在下次启动时是“结果不明”且没再跑，补过的也没再跑；截图 `bot-automations`、`bot-automation-form`（900×700）。mock agent 认 `quick`：只回一句、不调工具不问权限。

## 第 2 步的后半：常驻、托盘、登录时启动（2026-12-01）

- **托盘是单独的小程序 `ycode-tray`**（`src/ui/tray/tray.c`，CMake 目标 `ycode-tray`）：只链接 base、proto、os、`ui/lang` 和 socket 连接（`ui/link_socket.c`，它的 include 从 `ui_internal.h` 改成 `base/util.h`），不链接 CUI，不建窗口；`check-deps.sh` 检查 `ui/tray/` 只 include 这几层。Release 构建实测 phys_footprint 12 MB（窗口进程约 144 MB）。图标的像素在配置时从 `packaging/icons/tray/*.rgba` 生成 C 数组。macOS 的 bundle 里它在 `Contents/MacOS/ycode-tray`（`ycode` 构建后复制过去，打包脚本先签它再签 app），Windows 和 Linux 的安装规则里也有它。
- **平台层** `os/tray.h`：图标、用普通结构体描述的菜单、点了哪一行、图标状态（原样 / 加点 / 加警告）、系统的确认框、主循环和唤醒。`tray_mac.m`（`NSStatusItem` + `NSMenu`，accessory 程序不出现在 Dock，用 ARC 编译：菜单每次重建，手动管理会泄漏）；`tray_win.c`（第 7 批线 C，12-02）：隐藏的顶层窗口（消息专用窗口收不到 Explorer 重启时广播的 `TaskbarCreated`，收到就把图标加回去）上的通知区图标（`NOTIFYICON_VERSION_4`），左键、右键、键盘选中都弹出菜单，菜单每次按行重建，行的说明放在 Tab 后面（Windows 把它右对齐，像快捷键），子项前加空格缩进，`&` 换成 `+`（不然下一个字母带下划线）；点和警告直接画进图标的像素（红点、琥珀色三角，深色描边，深浅任务栏都看得见），用彩色图标；确认框是 `MessageBoxW`，按钮是系统自己的“确定 / 取消”。`ycode.exe` 和 `ycode-tray.exe` 在 Windows 上按 GUI 子系统链接（`/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup`，仍是 `main`），从资源管理器或登录时启动不再弹控制台；父进程重定向的输出照样拿得到（测试的 `$(...)`）。`tray_other.c` 是空的（Linux 不做）。
- **它是 core 的又一个客户端**（hello 的名字 `tray`）：只听所有客户端都收到的事件（项目、会话和摘要、`EV_BOT`、设置），记下菜单要的几个字段（会话最多 4096 个），有变化才重建菜单；每 15 秒唤醒一次刷新“下一次”的时间。core 不在时 socket 连接照常拉起它（`YCODE_CORE_EXE` 指向旁边的 `ycode`）。菜单：打开 ycode；等你的会话（每组最多 8 行，多的“还有 N 个”，标题中间省略到 40 字）；Bots（下一次的时间、运行中、已暂停）；暂停所有 bot 的定时（设置 `bots.paused`）；登录时启动；设置…；退出 ycode。有东西等你时图标加一个点。
- **退出**：有开着自动化的 bot 或在运行的会话时先用系统的提示框确认（“会停掉 N 个 bot 的定时”），然后发 `CMD_QUIT`，托盘跟着退出。打开窗口、打开某个会话、打开设置都是启动旁边的 `ycode`（`--open-thread=<id>`、`--open-settings`，窗口的 `main.c` 认）。
- **什么时候有托盘**：窗口收到 `EV_BOT` 且这个 bot 有开着的自动化（i3 的 2 位）时启动它（每个窗口进程一次，只在 core 是独立进程时；`ui_tray_ensure`）；登录项启动它；开“登录时启动”时也立即启动。每个数据目录一个（`run/tray.lock`）。没有开着自动化的 bot、也没开登录时启动，30 秒后自己退出（`YCODE_TRAY_LINGER`、`YCODE_TRAY_STAY`）。core 在有能触发的自动化时不因空闲退出（第 2 步前半）。
- **登录时启动** `os/autostart.h`：macOS 和 Linux 是 `autostart_posix.c`（`~/Library/LaunchAgents/dev.ycode.tray.plist` 带 `RunAtLoad`，在系统设置的“登录项”里看得到；`~/.config/autostart/ycode-tray.desktop`），Windows 是 `autostart_win.c`（`HKCU\…\Run`）。**以系统为准**，不自己存：设置窗口“通用 > 启动 > 登录时启动”在设置进入视野时读一次（不是每帧读文件），托盘的菜单项也读它；托盘启动时发现登记的路径不是自己（app 被移动）就重写（`yc_autostart_follow`）。设计里 macOS 13+ 用 `SMAppService`：它要求是签过名的 bundle，开发构建用不了，所以统一用 LaunchAgent，13+ 上同样出现在“登录项”里。`test_autostart` 在临时 HOME 下写、读、跟随、关掉。
- 自测 TRAY（socket 连接，`YCODE_TRAY_TEST=<文件>`：托盘不建真的图标，把菜单按行写进文件，从 `<文件>.click` 读点击，确认框按 `YCODE_TRAY_TEST_CONFIRM` 回答并记到 `<文件>.log`，`<文件>.stop` 让它退出）：建了带自动化的 bot 后窗口拉起托盘、菜单里有这个 bot 和下一次的时间；一个等权限的会话出现在菜单里、图标加点；暂停后显示“已暂停”；点“退出”先问（答否，托盘还在）；最后删掉 bot、停掉托盘。

还没做的：第一次打开定时时提示一次“要不要登录时启动”；图标的警告状态（断路器、渠道连不上，第 3 步以后才有）；Windows 的托盘（第 7 批）；bot 的模型和模式（记录里有列，界面上还不能设）；自动化接着某个会话跑（现在每次新会话）；渠道。
