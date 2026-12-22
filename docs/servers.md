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
| `core/ssh/srvlog.c` | 操作记录：自己的数据库 `<数据目录>/ssh/log.db`，`RK_SRVLOG` 分页 |
| `proto/sshtext.c` | core 和窗口都要用的纯函数：读地址（也认粘贴的 `ssh -p …`）、判断出错原因 |
| `ui/views/serversview.c`、`serverdlg.c` | 设置里的“服务器”和“操作记录”；添加、导入、密码、指纹、项目、说明、删除的对话框 |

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
- `tests/ssh/ui-check.sh [构建目录] [lab 目录|-] [截图目录] [many|lab]`：窗口。`many` 是 140 台，`WINDOW=1100x600`、`YCODE_LANG=zh-CN`、`YCODE_DARK=1` 换着看。
- `tests/ssh/shells.sh`：引号在六种登录 shell 上的情况。
- 单元：`YCODE_UNIT_ONLY=ssh build/ycode_unit`；fuzz：`sshconf`。

## 踩过的坑

- Windows 的 `ssh.exe`：stderr 必须是 overlapped 管道，否则第二次写就卡死。
- `'\''` 在 fish 和 tcsh 上不成立。
- 机器很忙时，连 `127.0.0.1` 也会报 `Can't assign requested address`（本机的临时端口用光），是暂时的；自测里会再试。
