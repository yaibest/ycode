# 服务器（SSH）

设计：[`docs/design/remote/servers.md`](design/remote/servers.md)（SV1–SV15）；计划：[第 22 批](plans/22-servers.md)。这里写实现、怎么测、踩过的坑。

服务器是 core 登记的一张表，连接一律由系统的 `ssh` 完成。不要和“SSH 远程环境”（`docs/remote.md`）混：那个把 core 装过去，这个什么都不装。

## 代码

| 文件 | 内容 |
|---|---|
| `core/ssh/ssh.h` | 这一块对内的全部接口：`yc_srv`、`yc_sshrun_*`、`yc_sshask_*`、`yc_srvlog_*` 和各个上限 |
| `core/ssh/servers.c` | `<数据目录>/servers.json`（0600）；`RK_SERVERS`、`RK_SERVER`、`RK_SSHCONF`、`RK_SSHADDR`；`CMD_SRV`；测试连接 |
| `core/ssh/sshconf.c` | 列出 `ssh_config` 的别名（跟 `Include`），读 `ssh -G` 的输出。纯函数，有 fuzz |
| `core/ssh/sshwrap.c` | 把命令编成对方任何登录 shell 都认的一个参数（八进制转义） |
| `core/ssh/sshrun.c` | 起一个 `ssh`：参数、环境、跳板机、输出、截止、取消（另起连接杀远端进程组） |
| `core/ssh/sshask.c`、`askpass.c` | ssh 的问题：`run/` 下的端点、排队、自动填密码；`ycode` 和 `ycoded` 都能当 askpass |
| `core/term/termhost.c`、`ui/term/termpanel.c` | 服务器的终端：`server_open`、`server_exit`；标签和“+”旁边的下拉 |
| `core/ssh/srvlink.c`、`ui/link_ssh.c`、`ui/env.c` | 环境在列表里的服务器上（`srv:<id>`） |
| `core/ssh/readonly.c` | 一条命令是不是只读（纯函数，有 fuzz）。加命令、参数都在它开头的表里 |
| `core/ssh/ownssh.c` | 一行命令自己用 `ssh` / `scp` / `sftp` / `rsync` 连到哪几台（纯函数） |
| `core/ssh/srvperm.c` | 权限：看不看得见、只读会话、四档、规则；审批条目的发起、撤回、应答；对话里的标题和提示 |
| `core/ssh/sshjob.c` | agent 的命令：排队、执行、输出（内存留头尾，长的写文件）、sudo 的密码、停止 |
| `core/ssh/srvtools.c` | 九个 MCP 工具；`core/mcp/mcp.c` 按会话决定给不给，挂起的调用每轮再来问一次（`yc_srvwait`） |
| `core/ssh/sftp.c` | SFTP v3 的编解码（纯函数，有 fuzz） |
| `core/ssh/sshsftp.c` | 一条 SFTP 连接：`ssh -s … sftp`、请求号、出错的说法（给人的、给 agent 的） |
| `core/ssh/sshfile.c` | 列、建、改名、删；传输；`RK_SRVDIR`、`RK_SRVXFERS`、`CMD_SRV_FILE` |
| `ui/views/serverfiles.c` | 服务器文件的窗口、传输列表、状态栏那一项 |
| `ui/views/srvask.c` | 审批卡片里服务器那一种 |
| `ui/views/ownsrv.c` | 对话里这九个工具的行：结果、用时、点了去哪（第 25 批，`docs/ui.md`） |
| `core/ssh/srvlog.c` | 操作记录：自己的数据库 `<数据目录>/ssh/log.db`，`RK_SRVLOG` 分页 |
| `proto/sshtext.c` | core 和窗口都要用的纯函数：读地址（也认粘贴的 `ssh -p …`）、判断出错原因 |
| `ui/views/serversview.c`、`serverdlg.c` | 设置里的“服务器”和“操作记录”；添加、导入、密码、指纹、项目、说明、删除的对话框 |

## 设置页的样子（2027-01-02）

- 和其他设置页同一套：左右留 20，框一律用 `kit_section`，节间 16；视图里不自己画底色和圆角。行由 `paint_ground` 画：只有分隔线和悬停的底色（让开分隔线）。
- **列表**：“导入…”“添加服务器…”在标签那一行的行尾（`ui_servers_actions`，由 `settingsview.c` 的 `tabs` 放），搜索独占一行。有分组时一组一个框，组名是框里的第一行，下面的行缩进一级；一个分组都没有时只有一个框，不写“其他”。
- 行里不重复：从 ssh 配置导入、名字和别名相同的，第二行只写“来自 ssh 配置”。右边只写给 agent 用的那些（档位，或橙色的“还没选项目”），没开放的不写。
- **详情**：几选一的控件放在行尾（`choice_row`），剩给文字的不到 240 才落到下面一行。
- 列表和操作记录都在框里虚拟化：看不见的行用空白占位，框的高度照样对。

## 终端标签（第 3 步）

- 就是普通的终端，只是 PTY 里跑的是 `ssh -tt`：`CMD_TERM_OPEN` 的 s1 空、s2 是服务器 id。属于打开它的那个 root 的面板，本机的工作目录是家目录；槽位、多窗口共用、尺寸的规则和本机 shell 一样（`docs/search-git-terminal.md`）。
- **登录是“客人”**（`sshrun.c` 的 `yc_sshguest_*`）：ssh 由别处启动（这里是 PTY），`sshrun` 只给参数、askpass 的环境和令牌，并照旧答问题、判断出错原因。不占 `sshrun` 的并发名额，也没有截止时间；取消以后不再答。`RK_SSHADDR` 解析完才起（`yc_guest_ready`）。
- **参数怎么进 PTY**：`yb_pty_open` 只会起 shell，所以起的是 `ycode` 自己，环境变量 `YCODE_SSH_PTY` 里是用 `\x1f` 连起来的参数，`yc_sshpty_main` 清掉这个变量后 `exec` ssh（`askpass.c`；`ycoded` 也认）。Windows 上由 PowerShell 读这个变量再起 `ssh.exe`，**没有在 Windows 上跑过**。
- 断开时 `EV_TERM_EXIT` 的 `ver` 带原因（`YC_SSH_*`），内容留着，行上写“已断开：原因”和“重新连接”；正常退出写“连接已结束”。
- 不让 core 在窗口关了以后继续留着（本机 shell 里有程序在跑时会留）：连接断了就断了，远端的东西该用 tmux。
- 入口：终端面板“+”旁边的下拉（最近 8 台、“连接到服务器…”、“服务器…”）、命令面板、管理页每行的终端按钮和详情里的“打开终端”。
- 记录里只有一行开始和结束，没有打了什么。
- 顺带修掉的老问题：任何终端退出后点“重新启动”，新 shell 的输出会被当成重连后重发的旧数据丢掉（`term_view` 记的已收字节数没清零）。现在由 `start_again` 一起清；自测 `term` 断开后重连会查到。

## 环境用列表里的服务器（第 5 步）

- “连接到远程…”的 SSH 里多一栏“服务器”（有服务器才显示）。选了以后目标那一栏变成只读，显示它的地址；名字先填成它的，自己改过就不再动。环境的路线是 `srv:<服务器 id>`，不抄地址。
- **每次连接（重连也是）都重新要一次**：`link_ssh.c` 没有参数就先等着（`yc_ssh_login.want`），窗口每帧看到后发 `CMD_SRV_LINK BEGIN` 给**本机的** core；core 用“客人”登录解析好，`EV_SRV_LINK` 回参数和 askpass 的环境；进去了发 `IN`（这时才记住密码、写一行记录），断了发 `END` 带 ssh 最后的话。所以改了地址、密钥、跳板机，下一次连接就用新的；密码从不到窗口。
- 没登录进去的不写记录：机器离线一夜会重试几百次。
- **在远程环境里也要能看到本机的服务器**：`RK_HOME_SERVERS`（和 `RK_SERVERS` 同一份内容，`yc_res_home_kind`）；ssh 的问题（`EV_SRV_ASK`）从本机 core 和当前环境的 core 都可能来，窗口按来源分开记、答回给问的那个。
- 服务器的名字由 core 放进 `EV_ENVS`（`server`；空的是已删除），改名或删除时重发。删掉以后连接直接失败并说明原因，设置的“连接的环境”里那一行有“选服务器…”，换了以后重新认机器身份。
- 只改服务器的地址不会重新认身份：连上的如果是另一台机器，照旧按“身份已变更”拒绝。
- 自测 `ui-check.sh env`：真的 ssh 登录测试容器，然后在本机另一个数据目录上跑 bridge（容器里没有 `ycoded`），所以装主机构建那一段不在这里测（它在 `tests/run.sh` 第 29 组）。

## agent 在服务器上（第 2 步）

**一次调用怎么走**：`ssh_exec` → `srvtools.c` 找服务器（id、名字，名字不分大小写）→ `yc_sshjob_new` 建任务 → `srvperm.c` 按 SV7 的顺序判断 → 放行就排队执行，要问就在会话里加一条 `IT_PERMISSION`（令牌 `srv:<任务号>`）→ 批准后跑的就是那个任务，不重新取参数。

- **审批是 core 自己的**：`cmd_permission` 看到 `srv:` 开头的令牌交给 `yc_srvperm_answer`，不转给驱动。`yc_permission_auto`（代为同意、bot 的自动模式）碰到它直接返回。条目的内容是 JSON（`YC_SRV_ASK_KEY`），窗口画成卡片；手机和 bot 的渠道拿到的是 `yc_srvask_text` 变出的纯文字。渠道里放不下全文时只给“拒绝”和“不在这个会话里用”，不给同意，免得同意了没看全的命令。bot 的完全访问也照样要问；别人也在说话的 bot 会话（`bot_low`）看不到服务器（`sees_here`）。
- **命令里看不见的东西都写出来**：控制字符写成 `\x1b`，零宽和改变方向的字符写成 `<U+202E>`。命令最长 16 KB，超过就拒绝，因为没法整条给人看。
- **“总是允许”**按整条命令加文件夹比。sudo、“生产”没有这一项。
- **“不在这个会话里用”**把会话 id 记进服务器的 `off`（最多 1000 个），管理页能看到有几个、一起清掉。由它开出来的会话也看不到：`yc_srvperm_sees` 沿着 `parent` / `origin` 往上每一层都要看得见。
- **不问两次**：YAgent 的 `ya_host.own_tool`（0.6.0）。Claude 的 `can_use_tool`、Codex 的 elicitation 问的如果是我们这九个工具，驱动直接答“可以”，由这里把关。按准确的名字比。ACP 的 agent 可能还会自己问一次。
- **挂多久**：Claude、Codex 3600 s；别的 25 s，先回任务号，之后用 `ssh_wait`。前台等 120 s（等人批准、等密码的时间不算）就变成“还在跑”。
- **sudo 的密码**：在“开始标记”之前看到随机标记才问人（`EV_SRV_ASK` 第 5 种）。没人给就关掉标准输入让 sudo 自己退，2 s 后还在就停掉。勾了“15 分钟不再问”的密码只在内存里，按（会话，服务器）存，最多 16 个。
- **输出**：给 agent 的去掉了终端控制序列（`yc_ssh_plain`）；头 8 KB、尾 24 KB 在内存，更长的全文在 `<数据目录>/ssh/out/<记录号>.txt`（单个 8 MB，一共 256 MB，超了删最旧的），用 `ssh_output` 一次取 32 KB。写盘跟不上时停读 ssh。
- **停止**：停会话、删会话、`ssh_stop` 都走 `sshrun` 的取消（另起连接杀进程组，再用 `ps` 看还在不在）。没批准的审批作废。
- **它自己跑 `ssh`**：`own_ssh` 是“提醒”时，审批卡片上多一行字，事后在对话里加一条提示（一轮里每台一次）；是“拒绝”时替人答“不行”，理由写明该用 `ssh_exec`。agent 开了全部放行就不会来问，只能事后提示。
- 环境变量（测试用）：`YCODE_SSH_FOREGROUND`（前台等几秒）、`YCODE_SSH_HOLD`（挂起几秒）。

**做不到的**：core 被杀掉或机器断电时，远端正在跑的命令不会停（下次启动记录标成“中断，不知道结果”）；要终端的 sudo（`requiretty`）；pi 没有接 MCP，用不了。

**行和记录互相找得到**（第 25 批）：每次调用把服务器、任务、记录、路径、结果写在它那一行上（`yc_srvtool_own`，`docs/agents-mcp.md`）。从行到“操作记录”只显示那一条（`ui_srvlog_show_row`，“全部记录”回到全部），从记录“到会话里”滚到那一行。文件窗口可以带路径打开（`ui_srvfiles_open_at`：`/` 开头的直接去，别的从登录目录算）；没有做到选中某个文件。

## 文件（第 4 步）

- **连接**：小操作（列、建、改名、删）按（服务器，会话）共用一条，闲 60 s 关，最多 8 条。每个传输自己一条，取消就是断掉它。一台同时 2 个传输，一共 6 个，再多就排队（256 个）。
- **上传**：先看目标；写到同目录的 `.ycode-<16 位随机>.part`，核对大小，再用 `posix-rename@openssh.com` 换上去。已有文件要明说“替换”，权限位照旧；目标是链接时换的是它指的文件，链接还在。对方没有 `posix-rename` 时先删再改名，中间有一小段没有那个文件。
- **取消、断线**：临时文件都删掉；断线时另起一条连接去删（不弹窗问密码），删不掉就在记录里说还剩哪个文件（`left`）。
- **下载**：同样先写临时文件。临时文件的路径记在 `<数据目录>/ssh/tmp/`，core 被杀掉的话下次启动时按它收拾，只删名字是我们那种样子的。
- **内存**：在途 32 块 × 32 KB，读写盘 256 KB 一次；release 构建传 1 GB，core 从 35 MB 到 41 MB。
- **agent 的三个工具**：先在线程池里看本机那一侧（在不在会话的文件夹里，跟完链接再比；多大；会不会盖掉东西），再走权限。列文件夹算只读。**上传**由 `write_ask` 管，默认“全部放行”也问。**下载**会写本机：只读会话拒绝；会话的模式允许不问就写（`yc_thread_mode_rank` ≥ 2）、又不盖掉东西时，才按档放行，其余都问。没有“总是允许”。上传批准以后文件变了（大小、时间）就不传。
- **做不到的**：不传整个文件夹（agent 的说明里让它先打包），不续传，不能用 sudo 的身份读写，单个 4 GB。一个文件夹列 1 万项，其余只报数；不是 UTF-8 的名字、带换行的名字也只报数。
- **窗口**（`serverfiles.c`，原型 `research/ycode-服务器文件.html`）：从列表里一台的“⋯”、详情的“文件”、命令面板的“服务器上的文件…”打开；`kit_modal`，大小按窗口定。中间是 `kit_file_browser`，列目录经 `RK_SRVDIR`；文件夹在服务器上变了（自己传完、改名、删除，或别的窗口做的），新版本一到就重列，选中的那项留着（`.version`）。拖文件进来、“上传…”、双击下载；同名的先问一次；生产服务器标出来。
- 传输归 core：关了窗口照传，状态栏显示哪台、几个、百分之几，点开就是那台的窗口。窗口开着时，拖进来的文件只给它，不会同时加到输入框或文件树。
- 1 万项的文件夹：调试构建里拿到结果那一帧 3.3 ms，之后每帧不超过 1.7 ms（自测 `files` 会打出来）。
- 对方登录 shell 一进来就打印东西时 SFTP 开不了头，报错里带上它打印的第一行。

## 要记住的

- **密码只在 core 的内存里**：`servers.json`、`log.db`、资源、日志里都没有；测试会在数据目录里搜一遍。
- **自动填密码**只在三条都满足时：内存里有；问题是这台自己的（`用户@主机's password:` 或 `(用户@主机) Password:`，和 `ssh -G` 解析的一致）；这次连接还没填过。其余一律问人。
- 问题最多等 100 s 没人答就算“不”。比设计里的 60 s 长，因为第一次连接常常要去别处查指纹；测试连接的截止时间在问人的时候停住。
- **跳板机**用 `ProxyCommand` 再起一个我们自己的 `ssh -W`，不用 `-J`：`-J` 起的那个不带我们的参数和 askpass 随机号。只支持一层；配置文件里自己写的多层跳板照旧由 ssh 处理。
- 记录放在自己的数据库，不占主库的 schema 号，也不受主库的新旧保护影响；删掉它只丢记录。
- `Match exec` 在 `ssh -G` 时就会执行，所以导入框里有它时不解析地址，点了才解析。
- `YCODE_SSH_CONFIG` 是测试用的：换掉 `~/.ssh/config`，所有连接都带上 `-F`。

## 测试

- `tests/ssh/lab.sh up|down <目录>`（`exec` 和 `files` 同时跑时各用一个：两边都在改同一个家目录）：一次性的 Debian 12 `sshd`（docker，只听 `127.0.0.1`）。账号 `dev`（密码 `lab-pw-1`，sudo 要密码）、`ops`（免密 sudo）、`keyonly`，和六种登录 shell 的 `s_*`；`lab.sh mate <目录>` 再加一个 `mate`（密钥登录，sudo 要密码）。没有 docker 退出 77。
- `tests/ssh/core-check.sh [构建目录] [lab 目录]`：`ycoded` 加 `ycode_wireclient`，约 12 s。
- `tests/ssh/exec-check.sh [构建目录] [lab 目录]`：agent 用工具，core 这一层：`tests/mock_claude.py` 的 “ycode ops: …” 照 Claude Code 的样子调工具，`wireclient` 当人来答（`perm` 等一条审批，`noperm` 断言没有）。分六部分，文件是第 5（agent）、第 6（人）部分，第 6 部分最后单独跑；约 70 s，`MB=1024` 换传输的大小；`PART=n` 只跑一部分，`KEEP=1` 留下数据目录。
- `tests/ssh/ui-check.sh [构建目录] [lab 目录|-] [截图目录] [many|plain|lab|term|env|exec|files]`：窗口，七种同时跑。`many` 是 140 台，还会打开连接远程的三种对话框；`plain` 是 20 台没有分组、从 ssh 配置导入的；`files` 传一个 `BIG` MB（默认 300）的文件，release 构建太快，看不到进度，用调试构建跑；`WINDOW=1100x600`、`YCODE_LANG=zh-CN`、`YCODE_DARK=1` 换着看。
- `tests/ssh/shells.sh`：引号在六种登录 shell 上的情况。
- 单元：`YCODE_UNIT_ONLY=ssh build/ycode_unit`；fuzz：`sshconf`、`readonly`、`sftp`。
- 真实的 Claude（haiku）和 Codex（gpt-5.6-luna）各跑过一次（12-23，最低的思考层级）：每条命令只问一次，结果对。传文件的工具用 haiku 再跑过一次：上传、列、下载各问一次，来回的文件一样。

## 踩过的坑

- ASan 构建里传大文件，内存涨的是它的隔离区（默认 256 MB），不是我们的缓冲：测试里设 `ASAN_OPTIONS=quarantine_size_mb=8`；速度也只有 release 的十几分之一。
- OpenSSH 对着一个文件 `OPENDIR` 回的是“没有这个文件”，要再 `STAT` 一次才知道是“不是文件夹”。
- Windows 的 `ssh.exe`：stderr 必须是 overlapped 管道，否则第二次写就卡死。
- `'\''` 在 fish 和 tcsh 上不成立。
- 机器很忙时，连 `127.0.0.1` 也会报 `Can't assign requested address`（本机的临时端口用光），是暂时的；自测里会再试。
