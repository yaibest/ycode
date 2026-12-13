# 远程：实现

设计在 [`design/remote/`](design/remote/remote.md)（[传输](design/remote/transport.md)、[平台](design/remote/platform.md)），计划是[第 9 批](plans/09-remote.md)。这里写做成了什么样、和设计不同的地方、怎么测。

**进度（2026-12-14）**：第 0 步做完；第 1 步（SSH）的主线做完：bridge、`link_ssh`、窗口内切换环境、askpass、同一次 ssh 会话里装主机的构建、远程时添加项目。第 2 步（libnpf）及以后还没开始。没做的列在末尾。

## 分层

| 文件 | 做什么 |
|---|---|
| `src/proto/route.c` | `yc_cmd_scope`：每种 `CMD_*` 要的权限档（VIEW / FULL / LOCAL），`yc_scope_allows` |
| `src/proto/hold.c` | 慢的远程客户端的积压，按键合并（纯函数，`test_hold`） |
| `src/proto/bridgeline.c` | bridge 那一行和主机脚本的 `ycode-need` 行：写和找（纯函数，`fuzz_bridge_banner`） |
| `src/proto/link.c` | 本机 link（家）常在，当前环境是远程时另有一条；事件合流、按来处标 `YC_FROM_HOME` |
| `src/core/clients.c` | `CMD_BRIDGE` 标出远程连接；权限档的检查；协议范围；retire 只看本机；远程的积压预算；`EV_NOTIFIER`；`EV_HELLO` 的 s1 |
| `src/core/remote/bridge.c` | `ycode --bridge` / `ycoded --bridge` |
| `src/core/remote/envs.c` | 环境目录 `remote/environments.json`、`EV_ENVS`、`CMD_ENV`、每个远程环境的窗口状态（`ui_state` 的 `env:<id>`） |
| `src/core/remote/browse.c` | `RK_BROWSE`：远程窗口添加项目时列那台机器的文件夹 |
| `src/core/headless.c` | `ycoded`：不链接 CUI 的 core（`--core`、`--bridge`、`--version`） |
| `src/os/machine.c` | `yc_machine_id`：数据目录里的 `machine.id`（随机 128 位） |
| `src/ui/link_ssh.c` | 系统的 `ssh -T`、找 bridge 那一行、按帧说话、退避重连、askpass 的本机端点、发构建 |
| `src/ui/askpass.c` | 本程序当 `SSH_ASKPASS`：问题经 `YCODE_ASKPASS` 指的端点交给窗口，答案写到标准输出 |
| `src/ui/env.c` | 当前环境、切换的顺序、身份检查 |
| `src/ui/views/envview.c` | 环境列表、“连接到远程”、连不上时的对话框、ssh 的问题、远程的文件夹浏览 |
| `tests/wireclient.c` | `ycode_wireclient`：用帧说话、不带窗口的测试客户端 |

## 第 0 步

- **权限档**：远程连接的第一帧是 `CMD_BRIDGE`（token、路线 `ssh`/`npf`、设备指纹、档 VIEW/FULL），之后才是客户端自己的 `CMD_HELLO`。bridge 和以后的辅助进程都这样标，`clients.c` 不解析别的东西。本机客户端的档是 LOCAL。每帧在交给 core 之前查 `yc_scope_allows`，不够的回 `EV_TOAST core-remote-refused`（`CMD_QUIT`、`CMD_RAISE` 只记日志不提示：远程 link 本来就不发）。没登记的 `CMD_*` 从任何客户端都会被拒，`test_route` 断言全部登记了（`CMD_KINDS` 是哨兵）。
- **协议范围**：`CMD_HELLO` 的 i3 是最低版本（0 当作只有 i1），ver 是能力位；core 取交集。不相交时远程客户端收到 `EV_HELLO i1=0, s1={"incompatible":true,"min","max"}`，写完再断开（`uv_shutdown`）。本机客户端照旧直接关。`YC_CAPS` 现在是 0（紧凑编码在第 2 步）。
- **retire 只看本机**：远程客户端的构建不同不再触发 `yc_core_retire`。
- **构建号**：`yc_build_number()` = 版本 + `+` + 配置时的提交号（`git rev-parse --short=10`，CMake 配置时取，不在 git 里是 `nogit`）。开发时提交后不重新配置，号码就是旧的：SSH 路线两边比的是号码，自己编的两边都要重新配置。`yc_build_id` 保留给本机的“文件被替换”。
- **EV_HELLO 的 s1**：`{machine, os, sep, home, build, remote, scope, route}`；base 是 core 的时钟（毫秒），`EV_PONG` 也带。UI 存在 `M.core`，`clock_skew` 还没有地方用（R7 的“3 分钟前”以后改）。
- **慢客户端**：远程客户端写出未取的字节过 `REMOTE_BACKLOG`（4 MB，`YCODE_REMOTE_BACKLOG`）后不再写，事件进 `yc_hold` 合并：同一条目的 `EV_APPEND` 接成一条、整条 `EV_ITEM` 顶掉之前的步骤（不越过同线程的 `EV_TRUNCATE`）、资源的快照顶掉同键之前的、线程和项目的状态类事件原位替换（保持位置，免得条目跑到线程前面）。降到一半再按预算写。合并后超过 `YC_HOLD_MAX`（16 MB）或 60 s 一个字节都没取，断开。`yc_clients_backlog`（B7：停读 agent 的依据）只算本机客户端。计数：`yc_clients_remote_stats`。
- **通知只发一处**：core 记每个远程客户端最近一次“人的”命令（不算 ping、订阅、ACK、窗口状态）的时间；`YC_NOTIFY_RECENT`（300 s）内有过的里面挑最近的，没有就都发。每个远程客户端在自己那份变了时收到 `EV_NOTIFIER`。`view.c` 的 `post` 在 `M.core.remote && !notify_here` 时不弹。本机窗口不收这个事件，照旧。
- **设置的作用域**：`ui/settings.c` 的 `env_scope[]` 列出环境的设置（agent、git 的工作树、检查器、翻译、bot、网络图片），其余是这台电脑的；文本设置都算环境的；`keys.*`、`ui.*` 算这台电脑的。远程环境当前时：`send_setting` 按键分给本机 core 或远程 core（两套请求号），`EV_SETTINGS` 按来处只取对应作用域的键。
- **ycoded**：`YCODE_HEADLESS`（默认开）。只链接 core、os、proto、base 和第三方库；macOS 上 ~29 MB（Debug、ASan）。Linux（Debian bookworm 容器，arm64）上 `ldd` 只有 libc。
- **没做**：请求号（R3/R4/R8）。现在“结果回给发起方”仍靠 `yc_requester`（命令处理期间的客户端 id，跟着任务走），对远程客户端一样成立；断线重连后旧请求的结果找不到人，和本机一样丢掉。

## 第 1 步：SSH

### bridge

- `ssh -T [-o ServerAliveInterval=15 -o ServerAliveCountMax=3] -- <目标> <命令>`。程序是 `YCODE_SSH`（测试的假 ssh）或 `ssh`。
- 主机上的命令是一段 `sh -c '…'`（不管用户的登录 shell）：用 `~/.ycode/bin/<构建号>/ycoded`；没有就用 PATH 上 `--version` 等于这个构建号的 `ycoded`；都没有就打 `\0ycode-need <uname -s> <uname -m>`，从标准输入读 `<字节数> <sha256>` 和内容，`sha256sum`（或 `shasum -a 256`）对上才 `chmod`、改名，删掉比前两个构建更旧的，再 `exec … --bridge`。客户端在 `YCODE_YCODED_DIR`、自己旁边、macOS 包的 Resources 里找 `ycoded-<os>-<arch>`；和自己同一种机器时也用旁边的 `ycoded`。找不到就回 `0 -`，链接失败并说“没有那种机器的构建”。
- bridge 连 `run/core.sock`，没有就 `yc_spawn_core` 起一个（15 s 内等它监听）；写一行 `\0ycode-bridge 1 <最低> <最高> <构建号> <机器 id> <token>`，再给 core 写 `CMD_BRIDGE`（路线 ssh、档 FULL：SSH 已经让这个人以本机用户身份进来了）。两个方向各有 8 MB 的未取上限，超过就停读另一边。
- 客户端找那一行时丢掉前面最多 64 KB（shell 启动时的输出），然后同一块里剩下的字节就是帧。

### link_ssh

- 和 `link_socket` 同样的接口和事件（`EV_LINK`），另有：15 s 一次 ping、45 s 没有任何帧算断；退避 0、0.5、1、2、5、10、30 s（±25% 抖动），连上 30 s 后从头算。ssh 的 stderr 留最后 2 KB，最后一行就是那一步的原话（`yc_link_ssh_status`）。`Permission denied`、`Host key verification failed`、`Could not resolve hostname`、主机密钥变了、协议不相交、找不到 bridge、身份变了：标为失败，不再重试。
- 远程 link 从不发 `CMD_QUIT`、`CMD_RAISE`；主机的 `EV_BYE`（那边完全退出）不传给窗口。
- **askpass**：传输线程在 `run/askpass-<pid>.sock`（0600；路径太长时在 `$TMPDIR`；Windows 是 `\\.\pipe\ycode-askpass-<pid>`）上听；ssh 的环境里加 `SSH_ASKPASS=<本程序>`、`SSH_ASKPASS_REQUIRE=force`、`YCODE_ASKPASS=<端点>`，没有 `DISPLAY` 时设一个。`main.c` 看到 `YCODE_ASKPASS` 且第一个参数不是 `--…` 就进 askpass 模式。窗口收到 `EV_ASKPASS`（link 自己造的，不上线），`envview.c` 弹对话框，问题里有 password / passphrase / PIN / Verification code 时输入框遮住。答案只写给那个 askpass 进程，不留。一次只答一个问题，第二个连接直接关（ssh 当作取消）。

### 窗口内切换环境

- `proto/link.c`：家 link（本机 core）一直在；`yc_link_remote_start` 起远程 link 后 `yc_core_send` 去远程，`yc_home_send` 总去家里。`yc_core_take_events` 先给远程的事件，再给家里那几种“这台电脑的”事件（设置、窗口状态、环境目录、`EV_RAISE`、`EV_BYE`、toast、`EV_CLIENTS`、`EV_ASKPASS`），标 `from = YC_FROM_HOME`；家里的其余事件丢掉。
- `ui_env_switch` 的顺序：存旧环境的窗口状态 → 编辑器的文档全部关掉（未保存的写进旧环境的备份）→ 资源副本全部丢掉并在旧 link 上退订（`ui_res_switch`：同一个键在另一个 core 上是另一个东西）→ 读模型作废（`model_forget_all` 按 GONE 事件走一遍）→ 标签关掉、session 的每根目录状态清空（`ui_session_reset`）→ 停旧的远程 link → 起新的，发 hello。切回本机不重连，只让本机 core 再问候一次窗口。
- **窗口状态**：本机环境的照旧存在本机 core 的 `window`；远程环境的也存在本机 core，键 `env:<id>`（`CMD_UI_STATE_SAVE` 的 s2）。远程 core 的 `EV_HELLO` 到了才向本机 core 要（`CMD_UI_STATE_GET`），这时那边的项目已经都到了。切换后、恢复之前 session 不保存（否则空窗口会被当成那个环境的状态存下）。
- **身份**：远程 core 的机器 id 第一次见到时记进环境目录（`CMD_ENV SEEN`）；以后不同就停住 link（`yc_link_ssh_fail("identity")`，链接仍算当前的，命令不会掉到本机 core 去），弹“身份已变更”。SSH 路线上这只是防误连（真正的主机认证是 ssh 的 known_hosts）。
- **入口**：命令面板的“切换到环境…”“连接到远程…”。连接对话框只要 SSH 目标和名字；加进目录后自动切过去。状态栏最左显示远程环境的名字。连接中顶部横条显示“正在连接 X：那一步”。
- **远程时添加项目**：`ui_add_project` 在远程环境里打开 `RK_BROWSE` 的浏览框（那台机器的家目录起，上一级、隐藏文件夹开关），选中后照常问工作区信任。
- “后台继续工作”的提示只对本机 core。

## 测试

`tests/run.sh` 第 29 组（`ONLY=29`）：

| 检查 | 怎么做 |
|---|---|
| bridge | 假 ssh 先打一行 motd 再 `exec ycode --bridge`；wireclient 找到那一行（junk=27）、hello 说 remote/ssh/FULL、机器 id 对得上；远程 `CMD_QUIT` 被拒，core 还在 |
| 档和版本 | wireclient 直连 endpoint 发 `CMD_BRIDGE view`：`CMD_ADD_PROJECT` 收到拒绝的 toast；另一个构建号的远程客户端不让 core retire；协议 5..9 收到固定格式的不兼容 |
| 通知 | 两个远程客户端：都没用过时都发；A 发了命令，B 收到 `EV_NOTIFIER 0` |
| ycoded | 假 ssh 跑 `ycoded --bridge`：加项目、mock agent 跑一轮、答审批、`mock-output.txt` 写出来 |
| 切换环境 | 自测 `YCODE_SELFTEST_ENVSWITCH`：假 ssh 先经 `SSH_ASKPASS` 要密码（窗口的对话框答 `secret`），再跑另一个数据目录上的 bridge；切过去、回本机、再切过去：两边的标签各自恢复，远程打开的文件是那台机器的内容，本机设置两边一样。截图 `envswitch-askpass`、`envswitch-browse`、`envswitch-remote`、`envswitch-home` |
| 装构建 | 同一个自测，假 ssh 用 `sh -c` 跑命令、临时 HOME：`ycoded` 被传上去、校验、装进 `~/.ycode/bin/<构建号>/` 并从那里跑 |

单元：`test_route`（全部 `CMD_*` 有档、VIEW/FULL/LOCAL 的边界）、`test_hold`。fuzz：`fuzz_bridge_banner`（两种行）。

Linux 上的无界面 core（计划第 0 步要先验证的）：2026-12-13 在 Debian bookworm 容器（OrbStack，arm64）里从源码编 `ycoded` 和 `ycode_wireclient`，经 bridge 加项目、mock agent 跑完一轮、答审批，通过。这是 Linux 上 core 的第一次真实运行。

## 还没做（第 1 步剩下的）

- `--env=<id>` 启动参数和 `ycode://env/<id>`；环境标志放到标题栏最左（现在是状态栏的面包屑）。
- Linux 上 bridge 拉 core 时用 `systemd-run --user`，linger 的提示。
- 表里“远程时行为不同的”：大文件、图片预览改成内存解码（去掉 R1 例外）、拖进输入框的文件上传、用系统应用打开、隐藏“在 Finder 中显示”、`localhost` 链接提示、CLI 登录回调的提示、未保存备份的本地副本。
- 同时操作：审批“已在别处答复”。
- Windows 当客户端（`ssh.exe`、askpass 要 `.exe`）没在 Windows 上试过。
- 发版产物加 `ycoded-linux-x64` / `-arm64` / macOS，安装包里带上（客户端找构建的地方已经留好）。
- 真机：从 Mac 连一台 Linux 跑一轮真实 agent、开终端、看 diff、拔网线再插回。
