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
| `core/ssh/srvlog.c` | 操作记录：自己的数据库 `<数据目录>/ssh/log.db`，`RK_SRVLOG` 分页 |
| `proto/sshtext.c` | core 和窗口都要用的纯函数：读地址（也认粘贴的 `ssh -p …`）、判断出错原因 |
| `ui/views/serversview.c`、`serverdlg.c` | 设置里的“服务器”和“操作记录”；添加、导入、密码、指纹、项目、说明、删除的对话框 |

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

## 要记住的

- **密码只在 core 的内存里**：`servers.json`、`log.db`、资源、日志里都没有；测试会在数据目录里搜一遍。
- **自动填密码**只在三条都满足时：内存里有；问题是这台自己的（`用户@主机's password:` 或 `(用户@主机) Password:`，和 `ssh -G` 解析的一致）；这次连接还没填过。其余一律问人。
- 问题最多等 100 s 没人答就算“不”。比设计里的 60 s 长，因为第一次连接常常要去别处查指纹；测试连接的截止时间在问人的时候停住。
- **跳板机**用 `ProxyCommand` 再起一个我们自己的 `ssh -W`，不用 `-J`：`-J` 起的那个不带我们的参数和 askpass 随机号。只支持一层；配置文件里自己写的多层跳板照旧由 ssh 处理。
- 记录放在自己的数据库，不占主库的 schema 号，也不受主库的新旧保护影响；删掉它只丢记录。
- `Match exec` 在 `ssh -G` 时就会执行，所以导入框里有它时不解析地址，点了才解析。
- `YCODE_SSH_CONFIG` 是测试用的：换掉 `~/.ssh/config`，所有连接都带上 `-F`。

## 测试

- `tests/ssh/lab.sh up|down <目录>`：一次性的 Debian 12 `sshd`（docker，只听 `127.0.0.1`）。账号 `dev`（密码 `lab-pw-1`，sudo 要密码）、`ops`（免密 sudo）、`keyonly`，和六种登录 shell 的 `s_*`。没有 docker 退出 77。
- `tests/ssh/core-check.sh [构建目录] [lab 目录]`：`ycoded` 加 `ycode_wireclient`，约 12 s。
- `tests/ssh/ui-check.sh [构建目录] [lab 目录|-] [截图目录] [many|lab|term|env]`：窗口，四种同时跑。`many` 是 140 台，`WINDOW=1100x600`、`YCODE_LANG=zh-CN`、`YCODE_DARK=1` 换着看。
- `tests/ssh/shells.sh`：引号在六种登录 shell 上的情况。
- 单元：`YCODE_UNIT_ONLY=ssh build/ycode_unit`；fuzz：`sshconf`。

## 踩过的坑

- Windows 的 `ssh.exe`：stderr 必须是 overlapped 管道，否则第二次写就卡死。
- `'\''` 在 fish 和 tcsh 上不成立。
- 机器很忙时，连 `127.0.0.1` 也会报 `Can't assign requested address`（本机的临时端口用光），是暂时的；自测里会再试。
