# 远程：实现

设计在 [`design/remote/`](design/remote/remote.md)（[传输](design/remote/transport.md)、[平台](design/remote/platform.md)），计划是[第 9 批](plans/09-remote.md)。这里写做成了什么样、和设计不同的地方、怎么测。

**进度（2026-12-29）**：第 0 步做完；第 1 步（SSH）的主线做完：bridge、`link_ssh`、窗口内切换环境、askpass、同一次 ssh 会话里装主机的构建、远程时添加项目、同时答审批。第 2 步做完：libnpf 0.9.28 vendored（本仓库的补丁 0001–0004）、主机的辅助进程、窗口的直连 link 和连接对话框的“直连”、紧凑帧、zstd、四条通道和跨通道的顺序、远程终端的信用、上传走大块通道。第 3 步做完主线：平台（`ycode-platform`，Go，https://github.com/yaibest/ycode-platform ）、主机在平台上注册和登录账号、认领码和浏览器登录、分享码和二维码、设备经配对链接连上、设备表、设置页（“本机作为主机”和“连接的环境”两个标签）。第 4 步在平台那边做了套餐和额度、中转服务器（按套餐、地区，主机测量、账号选择）、一键安装向导、公开仓库和发版；NAT 探测和打洞单独成了[第 16 批](plans/16-punch.md)，也做完了（平台 `v0.1.3` 起，2026-12-18）：能打洞就直连，打不通才走中转。UDP 信令、多个信令服务器还没做。远程桌面（第 19 批）做完，见下面那一节。在真实网络里跑过：香港的平台和中转（ycc.yai.best）、Windows 做主机（102windev）。没做的列在末尾。

**怎么用**（三种连法，都在命令面板的“连接到远程…”里）：

| 连法 | 要什么 | 适合 |
|---|---|---|
| SSH | 对方能 `ssh` 登录（用你的 ssh 配置和密钥）；对方没有 YCode 时自动装 | 服务器、开发机 |
| 直连 | 对方开了远程（设置 › 设备与远程 › 本机作为主机），它的地址、端口和直连密钥（那一页“复制密钥”） | 同一个局域网 |
| 平台 | 对方在一个平台上（同一页填平台地址，在浏览器里登录或用认领码加进账号），它给的配对链接或分享码 | 不在同一个网络、在 NAT 后面 |

连上以后状态栏最左边是环境的名字，旁边是连接方式和往返（悬停看详情：经 UDP 中转、WS 中转、直连或 P2P，为什么不在 UDP 上）。这台电脑连过的环境和保存的平台在“设置 › 设备与远程 › 连接的环境”里管理：切换、重命名、删除。平台和中转服务器怎么部署见下面的“部署平台和中转”。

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
| `third_party/ybase/src/os/machine.c` | `yb_machine_id`：数据目录里的 `machine.id`（随机 128 位） |
| `src/ui/link_ssh.c` | 系统的 `ssh -T`、找 bridge 那一行、按帧说话、退避重连、askpass 的本机端点、发构建 |
| `src/client/link_npf.c` | 直连环境：libnpf 的直连实例、`ycode` 服务、主通道上按帧说话 |
| `src/core/remote/host.c` | `ycode --remote-host`：主机的辅助进程（libnpf 只在这里跑） |
| `src/core/remote/hostcfg.c`、`hostrun.c`、`cli.c` | `remote/host.json`；core 拉起、看着、重启辅助进程；`ycode remote …` |
| `src/core/remote/service.c`、`servicetext.c` | 这台机器跑哪个构建（`~/.ycode/current`）、把 core 起在别的会话之外、`ycoded service`；`servicetext.c` 是不碰文件的那部分（`test_service`） |
| `third_party/libnpf/` | libnpf 0.9.28 和它的 AnLiu、mbedTLS；补丁和说明在 `README.ycode.md` |
| `src/core/ssh/askpass.c` | 本程序当 `SSH_ASKPASS`：问题经 `YCODE_ASKPASS` 指的端点交给窗口，答案写到标准输出 |
| `src/ui/env.c` | 当前环境、切换的顺序、身份检查 |
| `src/ui/views/envview.c` | 环境列表、“连接到远程”、连不上时的对话框、ssh 的问题、远程的文件夹浏览 |
| `tests/wireclient.c` | `ycode_wireclient`：用帧说话、不带窗口的测试客户端 |

## 第 0 步

- **权限档**：远程连接的第一帧是 `CMD_BRIDGE`（token、路线 `ssh`/`npf`、设备指纹、档 VIEW/FULL），之后才是客户端自己的 `CMD_HELLO`。bridge 和以后的辅助进程都这样标，`clients.c` 不解析别的东西。本机客户端的档是 LOCAL。每帧在交给 core 之前查 `yc_scope_allows`，不够的回 `EV_TOAST core-remote-refused`（`CMD_QUIT`、`CMD_RAISE` 只记日志不提示：远程 link 本来就不发）。没登记的 `CMD_*` 从任何客户端都会被拒，`test_route` 断言全部登记了（`CMD_KINDS` 是哨兵）。
- **协议范围**：`CMD_HELLO` 的 i3 是最低版本（0 当作只有 i1），ver 是能力位；core 取交集。不相交时远程客户端收到 `EV_HELLO i1=0, s1={"incompatible":true,"min","max"}`，写完再断开（`uv_shutdown`）。本机客户端照旧直接关。`YC_CAPS` 现在是 0（紧凑编码在第 2 步）。
- **retire 只看本机**：远程客户端的构建不同不再触发 `yc_core_retire`；SSH 装的新构建接替旧的是另一条路，见“常驻的服务”。
- **构建号**：`yc_build_number()` = 版本 + `+` + 配置时的提交号（`git rev-parse --short=10`，CMake 配置时取，不在 git 里是 `nogit`）。开发时提交后不重新配置，号码就是旧的：SSH 路线两边比的是号码，自己编的两边都要重新配置。`yb_build_id` 保留给本机的“文件被替换”。
- **EV_HELLO 的 s1**：`{machine, os, sep, home, build, remote, scope, route}`；base 是 core 的时钟（毫秒），`EV_PONG` 也带。UI 存在 `M.core`，`clock_skew` 还没有地方用（R7 的“3 分钟前”以后改）。
- **慢客户端**：远程客户端写出未取的字节过 `REMOTE_BACKLOG`（4 MB，`YCODE_REMOTE_BACKLOG`）后不再写，事件进 `yc_hold` 合并：同一条目的 `EV_APPEND` 接成一条、整条 `EV_ITEM` 顶掉之前的步骤（不越过同线程的 `EV_TRUNCATE`）、资源的快照顶掉同键之前的、线程和项目的状态类事件原位替换（保持位置，免得条目跑到线程前面）。降到一半再按预算写。合并后超过 `YC_HOLD_MAX`（16 MB）或 60 s 一个字节都没取，断开。`yc_clients_backlog`（B7：停读 agent 的依据）只算本机客户端。计数：`yc_clients_remote_stats`。
- **通知只发一处**：core 记每个远程客户端最近一次“人的”命令（不算 ping、订阅、ACK、窗口状态）的时间；`YC_NOTIFY_RECENT`（300 s）内有过的里面挑最近的，没有就都发。每个远程客户端在自己那份变了时收到 `EV_NOTIFIER`。`view.c` 的 `post` 在 `M.core.remote && !notify_here` 时不弹。本机窗口不收这个事件，照旧。
- **设置的作用域**：`ui/settings.c` 的 `env_scope[]` 列出环境的设置（agent、git 的工作树、检查器、翻译、bot、网络图片），其余是这台电脑的；文本设置都算环境的；`keys.*`、`ui.*` 算这台电脑的。远程环境当前时：`send_setting` 按键分给本机 core 或远程 core（两套请求号），`EV_SETTINGS` 按来处只取对应作用域的键。
- **ycoded**：`YCODE_HEADLESS`（默认开）。只链接 core、os、proto、base 和第三方库；macOS 上 ~29 MB（Debug、ASan）。Linux（Debian bookworm 容器，arm64）上 `ldd` 只有 libc。
- **没做**：请求号（R3/R4/R8）。现在“结果回给发起方”仍靠 `yc_requester`（命令处理期间的客户端 id，跟着任务走），对远程客户端一样成立；断线重连后旧请求的结果找不到人，和本机一样丢掉。

## 第 1 步：SSH

### bridge

- `ssh -T [-o ServerAliveInterval=15 -o ServerAliveCountMax=3] -- <目标> <命令>`。程序是 `YCODE_SSH`（测试的假 ssh）或 `ssh`。
- 主机上的命令是一段 `sh -c '…'`（不管用户的登录 shell）：用 `~/.ycode/bin/<构建号>/ycoded`；没有就用 PATH 上 `--version` 等于这个构建号的 `ycoded`；都没有就打 `\0ycode-need <uname -s> <uname -m>`，从标准输入读 `<字节数> <sha256>` 和内容，`sha256sum`（或 `shasum -a 256`）对上才 `chmod`、改名，删掉比前两个构建更旧的，再 `exec … --bridge`。客户端在 `YCODE_YCODED_DIR`、自己旁边、macOS 包的 Resources（旧的包）里找 `ycoded-<os>-<arch>`；和自己同一种机器时也用旁边的 `ycoded`（Linux 的包里 `ycoded` 和 `ycode` 装在一起）。都没有就向本机 core 下载（下面的“主机的构建”）；下载不到才回 `0 -`，链接失败并说明原因。
- **主机的构建**（2026-12-17，0.8.0 之后）：安装包不再带给主机用的构建（macOS 包从 4 MB 涨到 15 MB 就是带了三个 `ycoded`；去掉后约 4.9 MB），窗口在主机要、本机又没有时才下载：
  - **发布的形式**：`ycoded-<机器>.xz`（`tools/pack-hostbuild.sh`：xz -9e、32 MiB 字典、CRC64，x64 加 `--x86`、arm64 加 `--arm64` 过滤器；需要 xz 5.4）。0.8.0 的实测：linux-x64 8.43 → 3.06 MB，linux-arm64 7.88 → 2.80 MB，macos-arm64 5.91 → 2.04 MB（gzip -9 是 3.97 MB，zstd --ultra -22 --long 是 3.41 MB，不加过滤器的 xz -9e 是 3.19 MB）。Release 里是这三个 `.xz`，不再有不压缩的 `ycoded-linux-*`；手动装就 `xz -d`。Linux 的 job 在 Docker 外面压（镜像里 AlmaLinux 8 的 xz 5.2 没有 ARM64 过滤器），macOS 的在 `tools/package-macos.sh` 里签名后压。
  - link（`ui/link_ssh.c`）收到 `\0ycode-need` 且本机找不到时进 `NEED`（`yc_ssh_install`，带这次的 attempt 号），ssh 那边的脚本停在 `read` 上等；`env.c` 每帧看到新的 attempt 就向本机 core 发 `CMD_ENV HOSTBUILD`（s1 `linux-x64` 这种），切走环境时发 i2=1 放弃。
  - **本机存哪、存什么**：`<数据目录>/hostbuilds/<机器>/` 里 `ycoded.xz` 和 `info.json`：`version`（存给哪个版本的 ycode）、`build`（下载时本机的构建号）、`machine`、`file`、`codec`（xz）、`filter`、`xz_min`（能解它的最老的 xz：ARM64 过滤器要 5.4，x86 的 5.0）、`size` / `sha256`（.xz 的，就是签名清单里那个）、`raw_size` / `raw_sha256`（解开后的）、`from`（下载地址）、`at`（时间）。先改名 `.xz` 再原子地写 `info.json`：有 `info.json` 就说明旁边的文件是完整的。
  - **只留和本机 ycode 同一个版本的**：每次查找（IO 车道）都把 `hostbuilds/` 下面 `info.json` 不是这个版本、没有 `info.json` 或文件大小对不上的目录删掉（别的机器正在下载的那个除外），所以不会随更新越积越多；本机升级以后第一次连 SSH 主机时重新下载。
  - core（`core/remote/hostbuild.c`）：有这个版本的就直接 READY；没有就从这个版本的 Release 取 `SHA256SUMS` 和 `SHA256SUMS.minisig`，用更新的公钥（`YC_UPD_PUBKEY`）验签，`yc_upd_sums_find` 找出 `ycoded-<机器>.xz` 的摘要，下载到 `ycoded.xz.part`（`core/net` 的 `to_file`，新加的 `on_progress` 报字节数）；IO 车道核对 SHA-256，用 `media/unxz.c`（XZ Embedded）解开一次，确认是完整、没坏的 .xz（解开后不超过 128 MB）并算出解开后的大小和摘要，然后写 `info.json`。进度和结果是 `EV_HOSTBUILD`（CHECKING、DOWNLOADING、READY、FAILED，i2/i3 字节；READY 的 s2 是 `.xz` 的路径、s3 是 `info.json` 的内容；FAILED 的 s2 是 `core-hostbuild-*`），只发给要过的窗口，进度最多 150 ms 一次。同一种机器同时只下一份，最多 4 种同时下。截止：清单和签名各 30 s，文件 600 s、60 s 没有字节算断。`0.0.0` 或带 `-dev` 的版本没有 Release，直接说明（放进 `YCODE_YCODED_DIR`）。
  - **上传用存下的信息**：主机的脚本在 need 行里报自己的 xz 版本（`xz=5.4.6`，没有是 `xz=-`；`proto/bridgeline.c` 解析成 504 这样的数）。link 拿到 READY（`yc_link_ssh_build_ready(attempt, 路径, info)`，按 attempt 对上才用）后先按 `info.json` 核对文件（大小、SHA-256，存下以后被改过就不发）。主机的 xz 不低于 `xz_min`：原样发 `.xz`，头一行 `<字节数> <sha256> xz`（摘要就是签名清单里的），脚本核对后 `xz -dc` 解开再装；否则在本机解开、按 `raw_sha256` 核对，发 `<字节数> <sha256> raw`。本机自己有的构建（构建目录、`YCODE_YCODED_DIR`、Linux 包里的）照旧原样发 raw。按 256 KB 一块写给 ssh 的标准输入，每块写完再写下一块，`sent` 就是上传进度；写完进 `STARTING`，等主机的 bridge 行。失败时写 `0 -`，状态 `hostbuild:<id>`。
  - 界面：连接中的横条换成一张卡片（`view.c` 的 `paint_install_card`，内容由 `envview.c` 的 `ui_env_install_card` 算）：“正在把 YCode 装到 <名字>（<机器>）”，三步“下载到本机 / 上传到主机 / 在主机上启动”（本机已有时第一步是“本机已有”），做完的打勾，当前一步下面是进度条和“1.2 / 3.1 MB”，发的是 .xz 时写“已压缩（主机解压后 8.4 MB）”；还在核对签名清单、或字节数未知时是来回走的进度条。
  - 为什么经 core：出站 HTTP 只有 core 发（`core/net`）。为什么是 CMD + EV、不是资源：资源只从当前环境的 core 来，这件事归本机 core，而当前环境是远程那个；和 `EV_ENV_BACKUP` 一样走“这台电脑的事件”（`proto/link.c` 的 `home_kind`）。
  - 测试：`tests/run.sh` 第 29 组两次：先是 PATH 里没有 xz 的主机（macOS 的 `/usr/bin`）：从假的 Release（`tests/mock_net.py` 的 `/rel/`，大文件分块慢慢发；`YCODE_HOSTBUILD_FETCH=1` 不用本机的、`YCODE_HOSTBUILD_URL`、`YCODE_UPDATE_PUBKEY` 测试自己生成的钥匙）下载、本机解开、发 raw，看到三步和两张截图（`envswitch-install-download`、`envswitch-install-upload`），`info.json` 写了这个版本，事先放的别的版本的目录和旧布局的目录被删掉；再是 PATH 里有 xz 的主机：不再下载，`.xz` 原样发过去由主机解开。单测 `test_unxz`（xz 5.4.6 做的三种样本：不加过滤器、x86、ARM64；截断、改坏、上限、两个流、尾部垃圾）、`test_bridgeline`（need 行的 xz 版本）、`test_update`（`SHA256SUMS`）；fuzz `fuzz_unxz`，`fuzz_update`、`fuzz_bridge_banner` 也喂新代码。
- bridge 连 `run/core.sock`，没有就用 `yc_core_launch` 起一个（15 s 内等它监听）；写一行 `\0ycode-bridge 1 <最低> <最高> <构建号> <机器 id> <token>`，再给 core 写 `CMD_BRIDGE`（路线 ssh、档 FULL：SSH 已经让这个人以本机用户身份进来了）。两个方向各有 8 MB 的未取上限，超过就停读另一边。
- 客户端找那一行时丢掉前面最多 64 KB（shell 启动时的输出），然后同一块里剩下的字节就是帧。

### 常驻的服务

第 29 批第 6 步（[`reach.md`](design/bot/reach.md) BR6）：bot 住在一台不关机的机器上时，core 要一直在。

**跑哪个构建**

- `~/.ycode/current` 是一个链接，指向 `bin/<构建号>`。SSH 装的 `ycoded` 每次当 bridge 时看一眼（`yc_bin_adopt`）：自己的版本更新就把链接换成自己；版本一样时，后装的算。旧窗口连上来不会把它换回去。不在 `~/.ycode/bin` 里的 `ycoded` 不碰这个链接。
- bridge 把现在该跑的构建号写在 `CMD_BRIDGE` 的 s4 里。正在跑的 core 是另一个这样装的构建时，手上的活干完就退（`yc_core_superseded`）。不认识 s4 的旧 core 照旧跑着。
- 清理旧构建时，链接指着的那个不删。

**core 什么时候退**

- 分两种理由：`working()` 是手上有活，`resident()` 是有东西要一直等（能触发的自动化、开着的渠道、开着的远程）。空闲退出两种都看，让位只等第一种。
- 让位的 core 要是有第二种理由，退出时自己把下一个拉起来（`YCODE_CORE_AFTER`：等数据目录的锁最多 30 秒）。所以换构建时渠道最多断几秒。

**怎么拉起来**（`yc_core_launch`，bridge、`ycode remote`、让位都用它）：有装好的服务就叫服务；没有就 `systemd-run --user`；再没有就自己分离出一个进程。

**`ycoded service install | status | uninstall`**

| 系统 | 做什么 |
|---|---|
| Linux | 写 `~/.config/systemd/user/ycode.service`，运行 `~/.ycode/current/ycoded --core`（不是那样装的就写它自己的路径），被杀了会再起来。没人登录时也要跑，得有 `loginctl enable-linger`；它不成功就打印要用管理员执行的那一行 |
| macOS | 已有的 LaunchAgent（登录时启动） |
| Windows | 说明不支持 |

- 服务起来时，别的 core 还占着数据目录：它经 `CMD_BRIDGE` 的 i3 请对方让位，然后一直等锁。对方没干完活之前不会断。
- 服务的 core 从不因为空闲退出；`SIGTERM` 按“完全退出”处理。
- `YCODE_SERVICE` 读完就从环境里去掉，不传给 agent。
- 装在这台机器上的 agent 要用户自己登录。登录失效时 bot 会告诉主人，见 [`bots.md`](bots.md)。

**测试**：`tools/orb-bot.sh`，在 OrbStack 里建一台有 systemd 的 Ubuntu 跑一遍，跑完删掉（[`testing.md`](testing.md)）。没试过的：安装时没有开 linger 的用户、macOS 上的 `service`。

### link_ssh

- 和 `link_socket` 同样的接口和事件（`EV_LINK`），另有：15 s 一次 ping、45 s 没有任何帧算断；退避 0、0.5、1、2、5、10、30 s（±25% 抖动），连上 30 s 后从头算。ssh 的 stderr 留最后 2 KB，最后一行就是那一步的原话（`yc_link_ssh_status`）。`Permission denied`、`Host key verification failed`、`Could not resolve hostname`、主机密钥变了、协议不相交、找不到 bridge、身份变了：标为失败，不再重试。
- 远程 link 从不发 `CMD_QUIT`、`CMD_RAISE`；主机的 `EV_BYE`（那边完全退出）不传给窗口。
- **askpass**：传输线程在 `run/askpass-<pid>.sock`（0600；路径太长时在 `$TMPDIR`；Windows 是 `\\.\pipe\ycode-askpass-<pid>`）上听；ssh 的环境里加 `SSH_ASKPASS=<本程序>`、`SSH_ASKPASS_REQUIRE=force`、`YCODE_ASKPASS=<端点>`，没有 `DISPLAY` 时设一个。`main.c` 看到 `YCODE_ASKPASS` 且第一个参数不是 `--…` 就进 askpass 模式。窗口收到 `EV_ASKPASS`（link 自己造的，不上线），`envview.c` 弹对话框，问题里有 password / passphrase / PIN / Verification code 时输入框遮住。答案只写给那个 askpass 进程，不留。一次只答一个问题，第二个连接直接关（ssh 当作取消）。

### 窗口内切换环境

- `proto/link.c`：家 link（本机 core）一直在；`yc_link_remote_start` 起远程 link 后 `yc_core_send` 去远程，`yc_home_send` 总去家里。`yc_core_take_events` 先给远程的事件，再给家里那几种“这台电脑的”事件（设置、窗口状态、环境目录、`EV_RAISE`、`EV_BYE`、toast、`EV_CLIENTS`、`EV_ASKPASS`），标 `from = YC_FROM_HOME`；家里的其余事件丢掉。
- `ui_env_switch` 的顺序：存旧环境的窗口状态 → 编辑器的文档全部关掉（未保存的写进旧环境的备份）→ 资源副本全部丢掉并在旧 link 上退订（`ui_res_switch`：同一个键在另一个 core 上是另一个东西）→ 读模型作废（`model_forget_all` 按 GONE 事件走一遍）→ 标签关掉、session 的每根目录状态清空（`ui_session_reset`）→ 停旧的远程 link → 起新的，发 hello。切回本机不重连，只让本机 core 再问候一次窗口。
- **停止直连的顺序**（SC10，2026-12-23）：libnpf 的实例由用它的 transport 线程自己收：收到 quit 先把排着的命令交出去，再 `npf_stop`、`npf_destroy`，最后关 loop 的句柄；UI 线程只等它结束。以前是 UI 线程先销毁，那边可能还在调用里。自测 ENVLOOP：来回切 50 次，一半在连上之前就切走，ASan 无报告。
- **窗口状态**：本机环境的照旧存在本机 core 的 `window`；远程环境的也存在本机 core，键 `env:<id>`（`CMD_UI_STATE_SAVE` 的 s2）。远程 core 的 `EV_HELLO` 到了才向本机 core 要（`CMD_UI_STATE_GET`），这时那边的项目已经都到了。切换后、恢复之前 session 不保存（否则空窗口会被当成那个环境的状态存下）。
- **身份**：远程 core 的机器 id 第一次见到时记进环境目录（`CMD_ENV SEEN`）；以后不同就停住 link（`yc_link_ssh_fail("identity")`，链接仍算当前的，命令不会掉到本机 core 去），弹“身份已变更”。SSH 路线上这只是防误连（真正的主机认证是 ssh 的 known_hosts）。
- **入口**：命令面板的“切换到环境…”“连接到远程…”。连接对话框只要 SSH 目标和名字，或者从服务器列表里选一台（路线 `srv:<id>`，2026-12-23，`docs/servers.md`）；加进目录后自动切过去。状态栏最左显示远程环境的名字。连接中顶部横条显示“正在连接 X：那一步”。
- **管理**（2026-12-16）：设置页“设备与远程”分成两个标签，“本机作为主机”（原来的页面）和“连接的环境”（`ui_envs_page`，`views/envview.c`）。后者列出这台电脑的环境目录：每个环境显示怎么连（SSH 目标；直连只显示 `主机:端口`，路线里的密钥从不显示：`ui_env_route_text`，切换环境对话框里也改用它；平台环境显示平台名和主机号）和上次连接的时间，可以切换、重命名（`CMD_ENV SET` 只带 id 和名字）、删除（先确认；当前环境先切回这台电脑；core 删掉它的窗口状态和 `remote/<id>/`，不动那台机器）。下面列出保存的平台（`remote/platforms/<id>.json`：名字、指纹、几个环境在用），没有环境在用的可以删除（`CMD_ENV` 的 `YC_ENV_PLATFORM_DELETE`；还有环境在用时 core 拒绝并提示 `core-platform-in-use`）。这些都在本机 core 上（`yc_home_send`），当前是哪个环境都一样。测试：`YCODE_SELFTEST_ENVMANAGE=1`（40 个环境，小窗口，截图 `envs-page`、`envs-rename`、`envs-remove`）；`=3` 加 `YCODE_SELFTEST_PLATFORM=<配置>` 时还测平台在用时拒绝、不用了再删（手动）。
- **远程时添加项目**：`ui_add_project` 在远程环境里打开 YCode 自带的文件选择器，选文件夹（`ui_pick`，见 `docs/ui.md` 的“文件选择器”；和设置同级的浮动窗口，内容在里面滚动）：那台机器的家目录起，后退 / 前进 / 上一级、路径栏可点可输入、筛选、F5 重读、隐藏文件夹开关；左边是**那台机器自己的**位置（主目录、桌面、文档、下载，再是它的卷：Windows 的盘符、macOS 的 `/Volumes`、Linux 的磁盘和网络共享，`os/volumes_*`），右边是名称和修改日期。列目录经 `RK_BROWSE`（`key.n = 1`：每个文件夹带修改时间，问家目录时附上位置；格式在 `proto/browse.h`，`fuzz_browse`。旧版本的 core 不认 `n`，回原来的格式，照样能读，只是没有日期和侧栏；手机端仍用 `n = 0`）：还没到时返回 `CUI_FILE_LIST_PENDING`，浏览器每帧再问；家目录在 `""` 这个键下；F5 用 `ui_res_refresh`，等 `refreshing` 清掉。大小不随文件夹数变（远程时导出会话、设置里 agent 的命令、Dock 的图片也用它，选的是那台机器上的路径；输入框附件仍用这台电脑的系统对话框）；底部“取消 / 添加这个文件夹”固定在外面（选中的子文件夹优先，否则是当前文件夹），超过 `YC_BROWSE_MAX` 的个数写在左边。点窗口外或 Esc 关闭。选中后照常问工作区信任。
- “后台继续工作”的提示只对本机 core。

## 第 2 步：libnpf

- **submodule**：`third_party/libnpf`（fork `yaibest/libnpf` 的 `yaibest` 分支（2026-12-20 前叫 `ycode`），`README.ycode.md`）。嵌入构建的两个问题（`npf_target_options`、`NPF_PEERS`）和“用我们的 Monocypher”是那个分支上的第一个提交（原 `patches/0001-embedded-build.patch`）。`YCODE_NPF`（默认开）时 `ycode`、`ycoded` 链接 `npf_common`。只有 `host.c` 和 `link_npf.c` include `npf.h`。
- **主机**：`ycode remote enable [--port N] [--host ADDR]` 写 `remote/host.json`（开关、直连端口、随机 32 字节密钥，0600），告诉本机 core（`CMD_REMOTE`，本机档），没有 core 就起一个。core（自己的进程，不是进程内的）在开着远程时拉起 `--remote-host`，日志在 `remote-host.log`；它结束了 1 s 后再拉，60 s 内第 3 次就不再拉（`yc_remote_host_why`）。开着远程时 core 不空闲退出。辅助进程每 2 s 看一眼它的 core（`YCODE_HOST_PARENT`），core 没了就自己退出、放开端口。
- **辅助进程**：libnpf 直连实例（`NPF_ROLE_DIRECT`，`no_hosted_trust = 1`，不保存对象），只发布一个 app 资源 `ycode`（proto `ycode/1`）。每个被接受的服务一个本机连接：先写 `CMD_BRIDGE`（路线 `npf`、设备 = 会话的 `peer`、档 FULL：直连的密钥只给“全部”档的设备），之后两头搬字节；给 core 的积压过 4 MB 暂停通道（`npf_channel_pause`），通道满（`NPF_EBUSY`）就不读 core，等 `channel_writable`。最多 12 个设备。
- **core 的 hello**：经 `CMD_BRIDGE` 来的连接不再要求 hello 带 token（`CMD_BRIDGE` 已经证明过；辅助进程的设备不知道 token）。
- **窗口**：环境的路线 `direct:<主机>:<端口>:<64 位十六进制密钥>`（主机可以是 IPv6，从右边拆）。`link_npf` 建一个只主叫的直连实例（数据目录 `remote/<环境>/npf/`），对端 `NPF_CONNECT_KEEP`；每次会话起来就 `npf_service_open("ycode", "ycode/1")`，主通道就是连接。libnpf 的回调只记状态、唤醒传输线程；发命令在传输线程上（`NPF_EBUSY` 等 `channel_writable`）。连接对话框还只有 SSH，直连环境现在只能由测试或以后的设置页加。
- **紧凑帧**：`YC_CAP_COMPACT`。core 只对选了它的远程客户端、在发完它的 `EV_HELLO` 之后用紧凑形式；客户端的读取器（`compact_after_hello`）读到选了它的 hello 后切换。客户端到 core 仍是普通帧（命令少）。终端回显 1 字节：77 → 12 字节（`test_wire_compact` 断言 ≤ 14）。`fuzz_wire` 覆盖紧凑解码（解出来的再编码再解码，和普通形式一致）。

### 第 2 步之后加的（2026-12-14）

- **远程终端的信用**（`termhost.c`）：本机客户端仍是 `YC_TERM_CREDIT`（1 MB）；远程客户端 = 它确认的速率（按 `CMD_TERM_ACK` 之间的字节和时间，指数平滑）× `YC_TERM_REMOTE_WINDOW`（150 ms），限在 `YC_TERM_CREDIT_MIN`（32 KB）到 1 MB。窗口在远程 core 上每 8 KB 确认一次（`YC_TERM_ACK_STEP_REMOTE`，小于最小信用的一半，否则会互相等）。
- **zstd**：vendored 的 zstd 从只解压换成完整的单文件 `zstd.c`（同一个 1.5.7，上游脚本生成，`third_party/zstd/README.ycode.md`；CLAUDE.md 的选型表跟着改）。`proto/zc.c`：每个方向一个长期的流式上下文（窗口 256 KB，级别 1），每帧 `ZSTD_e_flush`。能力位 `YC_CAP_ZSTD`：core 在远程客户端的 `EV_HELLO` 之后压缩发给它的字节（客户端还说了 `YC_CAP_EARLY` 时，在第一屏之前的 `EV_CAPS` 之后就开始，第一屏也压缩，见 mobile.md）；客户端的读取器读到选了它的 hello 后，把同一块里剩下的字节和之后的都先解压（解出的上限 `YC_WIRE_MAX`，窗口上限 256 KB，解不开就断开）。客户端到 core 不压缩（命令少，也免得设置 key 这类秘密进上下文）。切换环境的自测会话里，紧凑帧之上又压到约 40%（core 断开时记一行）。`fuzz_zc`。
- **通道**（`proto/chan.c`）：辅助进程的连接在 `CMD_BRIDGE`（i2 = 1）之后两个方向都是记录：`u8 通道 ‖ u32 长度 ‖ 字节`，信用记录 `0x80`。core 按 `yc_chan_pick` 选通道：终端输出走终端通道；超过 64 KB 的帧走大块通道；一个键（资源键、线程的条目流）在大块通道上还有没交给 libnpf 的字节时，之后的帧也走大块（`yc_chan_wrote` / `yc_chan_handed` 按压缩后的字节算）。每通道 256 KB 信用，没信用时这条通道的帧进它自己的 `yc_hold`（合并）。每通道各自的压缩上下文。辅助进程把每条记录通道放在一条 libnpf 通道上（主通道是服务的，其余由主机这边第一次用时打开，优先级 0–3），`npf_channel_send` 成功后回信用；满了（`NPF_EBUSY`）就等 `channel_writable`。窗口的 `link_npf` 接受主机开的通道（按 tag），每条一个读取器，紧凑和压缩按主通道上 hello 的选择；hello 之前到的先放着。SSH 只有一条流，不分通道。`test_chan`，`fuzz_wire` 覆盖记录流。
- **切换环境的自测加了远程终端**：在远程环境里开终端，`yes … | head -c 2000000`，SSH 和直连两条路上 2 MB 都在 0.2 s 内全到（本机回环，不代表真实链路）。
- **自测的一个坑**：场景自己的步骤号不能和“完成”的值同一个范围，否则中间那几步会放普通步骤一起跑（之前偶发的“unknown agent mock”就是这个）。

## 第 3 步：平台

- **平台**：`ycode-platform`（Go，Apache-2.0，https://github.com/yaibest/ycode-platform ，公开；本地检出在本仓库旁边的 `../ycode-platform`）。WSS 里的 Noise XK、型号凭证注册（9 位编号）、签名的服务器列表、呼叫和握手转发、UDP 中转和 WS 中转、账号和网页、控制台、分享码、套餐和额度、中转服务器、NAT 探测和打洞（第 16 批）。没做：UDP 信令、多个信令服务器。和 ycode 的约定在它的 `CONTRACT.md`；它的 e2e 用真的 libnpf。自建：`ycode-platform serve --data DIR --public HOST`，`config [--link]` 导出平台配置。
- **平台配置**（`proto/platform.c`，`fuzz_platform`）：JSON 或 `ycode://platform/<base64url>`；id = 第一把根公钥的 SHA-256 前 16 位十六进制。主机存 `remote/platform.json`，设备（窗口这边的本机 core）存 `remote/platforms/<id>.json`（最多 8 个），经 `EV_ENVS` 的 s2 整份给窗口（libnpf 要根公钥和列表；UI 不读盘）。
- **主机**：`ycode remote platform import <文件|链接>`（辅助进程重启）、`login <账号> <口令>`、`claim <认领码>`、`pair [--uses N] [--hours H] [--label T]`、`password <口令>`。辅助进程有平台时是 `NPF_ROLE_NODE`：型号凭证、`no_hosted_trust = 1`、`machine_peers = 1`、`remote_admin = off`，同时仍监听直连。账号做所有者要 libnpf 的 `by_login`（一个只设这一位的模块，`npf_register_module`：内部接口，CONTRACT.md 第 2 节）；没有所有者时分享码会被平台拒绝。辅助进程和外面说话用文件：状态写 `remote/host-status.json`（编号、在线、所有者、错误；core 每 2 s 在 IO 车道读一次，进 `RK_REMOTE`），请求放 `remote/requests/<id>.req`（分享码、配对口令），回答在 `.out`；账号在 `remote/host-account.json`，平台回答后（收下或拒绝）删掉：拒绝的不再每秒重发，错误（平台的错误键和说明）进状态，有了所有者时清掉。
- **换了平台时重新注册**（2026-12-17）：节点在平台上的身份（编号、凭证）在 `remote/host-node`，它只属于那个平台。原来换平台（导入另一个平台、平台换了密钥重装）后还用旧身份，新平台一直回 `unauthenticated`，主机再也上不了线（102windev 在 ycc.yai.best 重装后就是这样）。现在文件夹里记着它的平台 id（`platform-id`）；辅助进程启动时对不上，就把旧文件夹改名为 `host-node.<旧 id>.old`（不删：换回去时可以手动放回）再起，在新平台上重新注册。没有这个标记的旧文件夹当作现在这个平台的。测试：`tests/run.sh` 平台组的 “another platform imported”。
- **分享码的二维码**（2026-12-14）：设置页“分享码”有了链接后，下面一行“二维码”是同一个链接（`third_party/qrcodegen`，Nayuki 的 C 版 1.8.0，MIT；中等纠错），176 像素的 canvas 里黑块白底、四个模块的留白，不随主题变色（扫码要对比度）；编码按链接缓存一次，每帧只画（暗的模块按行合成一块）。链接是秘密：二维码跟着它，下一个码来了就换。`tests/run.sh` 的平台那一段从设置页要一个码（`YCODE_SELFTEST_REMOTEPAGE=share`），有 OpenCV 时把截图里的二维码解出来和链接比。
- **配对链接带平台地址、电脑的名字**（2026-12-17，手机端真机试用时发现）：分享码的链接后面加 `?a=<平台服务器的主机>`（`core/remote/host.c` 的 `pair_address`，443 不写），还没有这个平台的设备（手机）据此取 `https://<a>/.well-known/ycode-platform.json`，id 和链接里的对得上才导入；旧的解析忽略 `?` 之后。设置页“本机作为主机”多一行“这台电脑的名字”（`remote.name`，留空用系统主机名去掉 `.local`），core 在 `EV_HELLO` 的 s1 里带 `name`，设备上没被人改过名的环境跟着它（手机端的 `named`，`docs/mobile.md`）。
- **认领码**（平台网页“添加电脑”，2026-12-14）：`XXXX-XXXX-XXXX`，12 个 `23456789ABCDEFGHJKMNPQRSTUVWXYZ`，15 分钟、一次。`yc_claim_code`（`core/remote/hostcfg.c`）宽松地读（小写、空格、横线）并规整；`yc_host_claim_write` 把它写成 `host-account.json` 的 `{"login":"#claim","password":码}`，辅助进程照常 `account_login`，平台让这个账号成为所有者（受套餐的电脑数限制）。两个入口：`ycode remote claim <码>`；设置页“设备与远程”在没有所有者时多一行输入框，`CMD_REMOTE` 的 `YC_REMOTE_CLAIM`（s1 码）在 IO 车道写文件，码不对时提示 `core-claim-bad`。测试：`test_claim_code`（单元）；`YCODE_SELFTEST_REMOTEPAGE=1 YCODE_SELFTEST_CLAIM=<码>` 对着跑着的平台从页面认领，截图 `remote-page-claimed`（手动）；自动的在 `tests/run.sh`（见下）。
- **在浏览器里登录**（2026-12-14，`core/remote/hostlink.c`；平台的 `links.go`）：设置页“设备与远程”的“在浏览器里登录”（`CMD_REMOTE` 的 `YC_REMOTE_LINK`）或 `ycode remote link`。core 在 IO 车道读 `remote/platform.json`，网页地址取服务器地址的 host:port（`wss` → `https`、`ws` → `http`，`yc_link_web_base`：网页和信令是同一个监听），经 `core/net` `POST /api/link/start`（不带会话：它不是浏览器）拿到设备码、用户码（`XXXX-XXXX`）和网页地址；网页地址必须是平台自己的，否则不打开。发起的窗口收到 `EV_REMOTE_KEY` i1 2（s1 网页，s3 码）就用系统浏览器打开，设置页显示“在浏览器里核对码 …”；用户在网页上登录、核对码、允许。core 按平台给的间隔（默认 3 s，`slow_down` 加 2 s）`POST /api/link/poll`，允许后拿到一个认领码，照认领码的路写 `host-account.json`；`EV_REMOTE_KEY` i1 3 结束（s2 有值是失败）。拒绝、过期（10 分钟，最多轮询 15 分钟）、连续 10 次网络失败都结束并提示（`core-link-*`）。一次只有一个：再发起就丢掉旧的。状态也写 `remote/link.json`（`starting`、`waiting`、`approved`、`denied`、`expired`、`failed`），`ycode remote link` 等它：打印网页地址和码（在任何设备的浏览器里打开都行，适合没有屏幕的服务器）。
- **中转节点的测量**（2026-12-14，`core/remote/hostprobe.c`；平台的 `nodes.go`）：主机的辅助进程在线时每 10 分钟（设置页“重新测”：`YC_REMOTE_PROBE`，经请求文件 `probe`）用应用请求 `relay_nodes` 向平台要节点（它账号的套餐包含哪些、在不在线、负载、UDP 中转地址），一个 UDP 套接字给每个节点发 5 个 16 字节的探测（`YCPROBE1` + 节点序号、次序、这一轮的随机数），间隔 200 ms，最后一个后再等 1.5 s；回包（`YCPROBR` | 负载 | 同一个随机数）算往返，取中位数和丢包。最多 64 个节点。结果写 `remote/nodes.json`（core 每 2 s 和状态一起读进 `RK_REMOTE` 的 `nodes`，设置页“中转节点”列出：地区、档位、在不在套餐里、延迟或“无回应”“离线”），并用 `probe_report` 交给平台（用户端网页的“中转节点”显示每台电脑测到的）。设备一侧（窗口）还不测。
- **账号的中转节点选择**（2026-12-14）：设置页“使用的中转节点”（`YC_REMOTE_RELAY`，s1 节点编号，空是自动；请求文件 `relay_pref`）或 `ycode remote relay <节点|auto>`，辅助进程发 `relay_pref_set`，平台的回答就是新的列表。列表每分钟要一次（`YC_LIST_EVERY_S`，不测），`remote/nodes.json` 带着 `pref`、`pref_name`、`pref_prev`、`pref_by`（`web` 或 `computer <编号>`）、`pref_at`、`pref_state`（`ok`、`fallback`）。设置页：选择、`fallback` 的提醒、一周内别处改过的“在别处改过”和“改回去”。
- **一台机器上的第二个主机**：同样的硬件换一把钥匙，平台按 libnpf 的规则当作克隆（第一台在线时拒绝），这对真实使用是对的。测试和演示要在一台机器上跑几个主机时，用 `YCODE_NPF_HW_INFO`（`"a|b|c"`，交给 libnpf 的 `hw_info`）和 `YCODE_NPF_SERIAL` 给它一套自己的硬件。
- **设备**：路线 `npf:<平台 id>:<编号>`。`link_npf` 在平台模式下是不带凭证的 `NPF_ROLE_NODE`（没有编号；`local.json` 留着，第一次配对后钉住主机公钥，重启后直接 IK），对端按编号、`NPF_CONFIGURED`，第一次带分享码或配对口令（libnpf 自己分辨），之后不再带。配对链接 `ycode://pair/<平台>/<编号>/<码>`；连接对话框“平台”：贴配对链接（或编号加口令），这台电脑没有这个平台时再贴平台链接。
- **设置页**：有平台时显示平台名、编号、在线、有没有所有者、退出；“新的码”经 core 向辅助进程要一个分享码，显示链接、可复制。没有平台时可以贴平台链接。
- **libnpf 补丁 0002**：默认路由在 VPN 上时，libnpf 绕开 VPN 连平台；连不上（回环、局域网、只能经 VPN 到的）就一直绕开。现在连不上也换另一条路（这台开发机就是这种情况，测试里第一次 “cannot connect” 之后就连上了）。
- **测试**：`tests/run.sh` 第 29 组起一个本机的平台（dev TLS，回环端口），主机导入、开启、登录、等在线和所有者、生成分享码，窗口用配对链接切过去，同样的标签、设置、远程终端检查；core 日志有 `connected remote by npf`。平台的二进制从 `YCODE_PLATFORM_BIN` 或检出旁边找，没有就跳过并说明。

## 平台地址（2026-12-14）

- **输入框**（`ui/views/platfield.c`，设置页“设备与远程”和环境对话框共用）：填平台的地址（`plat.example.com`、`https://h:端口/任意路径`）、贴链接（`ycode://platform/…`）或配置的 JSON。链接和配置直接用；地址先“查找”：`CMD_REMOTE FETCH`（s1 地址）→ core 的 `core/remote/platfetch.c` 经 `core/net` 取 `<scheme>://<host[:port]>/.well-known/ycode-platform.json`（没写 scheme 就是 https；http 只许本机；至多 `YC_PLATFORM_MAX` 64 KB，20 s），解析后和本机留着的平台（`remote/platform.json`、`remote/platforms/*.json`）按 `server_url` 的主机比：同一个主机、根公钥不同就是 `changed`。回答只给发起的窗口：`EV_REMOTE_KEY` i1 4（s1 配置，s3 `{name, id, url, changed, old}`，或 s2 原因 `core-platform-*`），同时写 `remote/platform-fetch.json` 给命令行。core 不存它，窗口或命令行确认后才走原来的导入（`YC_REMOTE_PLATFORM` / `YC_ENV_PLATFORM`）。
- **确认**：查到后显示平台名和指纹（id 的 16 位十六进制分成四段）；`changed` 时显示警告（新的和原来的指纹），按钮变成红色的“仍然使用”。不静默切换。
- **官方配置**：构建时 `-DYCODE_OFFICIAL_PLATFORM=<JSON 或链接的文件>`，CMake 把它编进生成的 `official_platform.c`（`yc_official_platform()`，`proto/platform.h`）；没给就是 NULL。有的时候，没设平台、输入框是空的就多一行“用官方平台（名字 · 指纹）”；没有就只显示“未设置”。官方的配置现在还没有（之后由用户提供）。启动时不连它：只有开远程或加平台环境时才用。
- **平台这边**：`GET /.well-known/ycode-platform.json` 给出和 `ycode-platform config` 一样的配置（`Cache-Control: no-cache`）。
- **命令行**：`ycode remote platform set <地址 | 链接 | 文件 | official> [--yes]`。地址经 core 查（没有 core 就起一个），打印名字和指纹；`changed` 时不加 `--yes` 就拒绝（退出码 2）。`import` 照旧。
- **测试**：单元 `test_platform_address`；`fuzz_platform` 也把输入当地址解析；`tests/run.sh` 第 29 组用本机的 `http.server` 给出配置、再放一份根公钥不同的旧配置，自测 `YCODE_SELFTEST_PLATFIELD` 查找并检查警告（截图 `remote-page-platform`）；`tools/orb-e2e.sh` 的第二台电脑用 `platform set https://<平台>` 加入，先被旧配置拦下、再加 `--yes`。

## 部署平台和中转（2026-12-16）

平台和中转服务器的部署写在平台仓库的 [`docs/deploy.md`](https://github.com/yaibest/ycode-platform/blob/main/docs/deploy.md)（[中文](https://github.com/yaibest/ycode-platform/blob/main/docs/deploy.zh-CN.md)）。要点：

- **一个程序两个角色**：`ycode-platform serve` 是平台，`ycode-platform relay` 是中转服务器（用控制台给的令牌加入平台，不存数据）。端口都是 TCP 443、UDP 3478；UDP 不通时会话走 TCP 443 上的 WS 中转。
- **一键安装**：`curl -fsSL https://github.com/yaibest/ycode-platform/releases/latest/download/install.sh | sudo sh`。在终端上不带参数是向导（中文或英文；先列出这台机器上装了什么；安装平台或中转时先选装成 Linux 服务还是 Docker 容器，没有 Docker 时可以先装上；每项输入时检查，最后确认才改）；带参数就不问（控制台给中转的那行、`tools/orb-e2e.sh` 都这样用；`--docker` 装成容器）；`--update` 把服务换程序、把容器换镜像，设置保留。下载按发布密钥签名的 `SHA256SUMS` 检查。
- **平台的四种访问方式**：自己的域名加 Let's Encrypt（`tls-alpn-01`，公网要能到 443）、WAF 或反向代理后面、自己的证书、测试用自签名（YCode 用平台链接导入，不能按地址取配置）。
- **反向代理后面**（2026-12-16；任何一种：nginx、Caddy、Traefik、WAF、负载均衡、CDN）：`serve --behind-proxy`（`YCP_BEHIND_PROXY=1`）明文 HTTP 监听，给 YCode 的地址仍是对外端口上的 `wss://`（原来的 `--no-tls` 会把地址也写成 `ws://`，HTTPS 代理后面的客户端连不上：安装程序原来的“代理”模式就是这样，已改）。`--trust-proxy`（`YCP_TRUST_PROXY`）列出可信的代理，只对它们采信 `X-Forwarded-For`（从右往左第一个不是我们代理的地址；客户端自己写的在左边，不信），否则平台看到的都是代理的地址。向导不分代理的种类：装好后打印一份通用的清单（站点和证书、转发到本机端口、WebSocket 升级和长超时、`X-Forwarded-For`、带防护的代理要放行 `/sig` `/relay` `/node` `/.well-known/ycode-platform.json` `/api/link/` `/api/whoami` `/install.sh` `/install/` `/healthz`、UDP 直连），配好后从外面检查网页、平台配置、`/sig` 的 WebSocket 升级（`101`）、客户端地址有没有传过来。监听地址按代理在哪里运行来选：本机且装了 Docker 时监听 Docker 网桥 `docker0` 的地址（通常 `172.17.0.1:8080`），本机程序和任何 Docker 网络里的代理（雷池这类 WAF、Nginx Proxy Manager 等不能用 `127.0.0.1`，那是容器自己的）都填这个上游，外网访问不到；信任 `127.0.0.1` 和 Docker 网段（`172.16.0.0/12` 及本机 `192.168.x`、`10.x` 的 Docker 网络）；服务 `After=docker.service`，容器用主机网络自己监听；ufw 启用时提议只给这个端口放行 Docker 网段，卸载时删掉。没有 Docker 时 `127.0.0.1:8080`；代理在别处时 `0.0.0.0` 只信任它的 IP；也可以自己填。代理在本机且装了 nginx 时，另外可以让它写好 `conf.d/ycode-platform.conf`（`nginx -t` 通过才重新加载）。实测（OrbStack Ubuntu 24.04，代理是独立 Docker 网络 `172.22.222.0/24` 里的 nginx 容器，上游 `172.17.0.1:8080`）：服务和容器两种都通过四项检查，别的电脑看到自己的 IP；ufw 默认拒绝时不加规则连不上、加了就通；重启后平台照样监听 `172.17.0.1`。
- **中转服务器**：控制台“中转服务器 › 添加”（名字、地区、哪些套餐可以用），给出含令牌的两行（Linux、Docker）；向导里可以直接贴整行。一次呼叫的中转按被计费账号的套餐挑：账号选定的，否则被呼叫的电脑测得最近的，再看空闲。
- **Docker**：`ghcr.io/yaibest/ycode-platform`、`ghcr.io/yaibest/ycode-relay`（amd64、arm64；发版时 `X.Y.Z`、`X.Y`、`latest`，主分支 `main`）。设置走环境变量（`YCP_DOMAIN`、`YCP_PUBLIC`、`YCP_ADMIN`、`YCP_JOIN`、`YCP_CONTROL` 等）。
- **发版**：平台仓库打 `vX.Y.Z` 标签，CI 测试后把签名的 Linux 二进制、`SHA256SUMS`、签名、`install.sh` 发到 GitHub Release，把两个镜像推到 GHCR。发布密钥在仓库的 secret `RELEASE_KEY`（本机 `~/.config/ycode-platform/release-github.pem`）。
- **备份**：`/var/lib/ycode-platform/keys.json` 是平台的身份，丢了所有电脑和设备都要重新导入；`state.json` 是账号、设备、套餐、中转服务器。
- **测过的**（2026-12-16，OrbStack 的 Ubuntu 24.04）：向导用中文装平台（自签名）、用控制台的整行装中转并加入、英文更新、`--update`、卸载、只带参数不问、没有终端时先说缺什么；服务装在这台机器的 nginx 后面（写配置、四项检查全过、客户端 IP 传过来）；向导先装 Docker 再装成容器、放在另一个代理（主机网络的 nginx 容器，像 WAF 那样部署）后面（经 Docker 端口映射仍拿到客户端 IP，伪造的 `X-Forwarded-For` 不被采信）；中转装成容器、贴控制台的 Docker 那行、经 WAF 加入；两个容器 `--update`；卸载中转容器。

## 真实网络里的远程（2026-12-15，ycc.yai.best）

在香港的一台服务器上部署了平台和一个中转节点，这台 Mac（经 Clash TUN 上网）做窗口，服务器上的 `ycdemo` 用户做主机，得到这几项：

- **UDP 不可靠时换 WS**（libnpf 的 yaibest 分支上原 `patches/0003` 那个提交）：这条路上小包（绑定）偶尔能来回、会话数据却丢，UDP 中转从来不会被判"死"，会话卡在上面。现在 UDP 中转承载会话时的坏迹象累加（依赖时静默 1、有数据在途时对方静默 2（静默从“最后一次收到对方”和“数据开始在途”里较晚的那个算起，同路径自己的忙时静默；说了静默之后又过 5 s 仍静默再加 1：检查来晚时不一次算两个）、5 s 的窗口里重传超过 30 % 3，但只在什么都送不到时（AnLiu 最后一次测到交付已过 5 s；从没测到时还要一次往返都没有：只发过一点点的会话，套餐的中转限速丢一阵突发也会重传很多）；还在交付的只记一行"拥塞"，不算（家里的线路实测：UDP 两个方向 16 Mbit/s 都不丢，大传输时重传 30–99 % 但仍在交付，换 WS 一样会拥塞，还要在 WS 上待 10–40 分钟）；60 s 内到 3；会话起来 5 s、有数据在途、却一次往返都没测到（握手的小包过去了、数据过不去）直接到 3。一次短暂的卡顿（对方忙）或一次超速的上传都不够：orb 测试里大文件上传时误判过两次），够了就把这个节点的 UDP 中转标成不可靠 10 分钟（之后翻倍，最多两次；换网络清掉；UDP 中转连续 10 分钟没有坏迹象就不再翻倍）：会话向平台要 WS 中转（不再在 NAT 画像里报"没有 UDP"：画像也决定打洞），连接不断，原地换过去。窗口每条连接新建一个 libnpf 实例，剩下的时间由 `link_npf.c` 记在进程里（`npf_node_info.relay_udp_bad_ms` → 下一个实例的 `npf_relay_udp_bad_set`），所以下一次连接直接从 WS 开始。实测：连上 15 s 后换到 WS，之后 2 MB 的终端输出正常。2026-12-16 修了一个误判：对方静默原来只从最后一次收到对方算起，会话空闲几秒（对方没话说）后发出一个请求，25 ms 后就算成“对方静默 7.5 s、有数据在途”，两次就把好好的 UDP 中转换成 WS（Windows 经平台中转连 Mac；平台抓包显示每个包都有回应）；测试是 libnpf 的 `test_path_health.c` 的 `peer_quiet`。
- **中转节点上半路换方式的一侧没被告知"已接受"**（平台 `relay.go` 的 `replace`）：节点对没被告知接受的分配只转发 64 KB（`pendingSide`），半路从 UDP 换到 WS 的一侧到了这个上限就全丢，会话停住。平台自带的中转直接置位，所以只有独立节点会这样；现在换方式时给节点发 `accept`（`TestSwitchAcceptOnNode`）。
- **节点每分钟重连一次**：节点等平台的消息最多 60 s，平台只在有分配时才写；现在平台对每次统计回一个 `ack`（`TestRelayNode`）。
- **装平台时等满 30 s**：`--domain` 的证书只认域名，健康检查改成带域名问 127.0.0.1（`--resolve`）。
- **远程主机的更新提示出现在窗口里**：见下面"状态栏的连接方式"后面的"本机的资源"。
- **中转节点上，配对晚到时 WS 那一边没被告知**（平台 `relaynode.go` 的 `pairIDs`）：半路换 WS 时平台先给节点 `alloc` 再给 `pair`，设备拿到分配就连 WS；`pair` 晚到时节点把两边配上，却没告诉已经连着的 WS 一边，它一直等到另一边也换 WS（orb 里 20 s）。现在配上时补发"已配对"（`TestPairTellsWS`）。
- 注意：libnpf 的 UDP 和第一次信令在有 VPN 时绕开它走 `en0`（`node_network.c`），所以 Clash 的规则管不到 UDP；信令第一次超时后才走默认路由。

## Windows 做主机（2026-12-15，102windev）

- 第一次让 Windows 当远程主机：Release 构建，`ycode.exe remote platform set ycc.yai.best` / `enable` / `login`，辅助进程在线，Mac 的窗口经平台连上，那边的 Codex（OpenCode Go 档案）跑通一轮。
- 查出来的：**命令行在 Windows 上说的话 core 收不到**：`ycode remote …` 写完一帧 hello、命令、goodbye 就关管道，Windows 的命名管道关得快了，core 还没读的部分就没了（core.log 里每次都是 "gone without a goodbye"，开远程、查平台地址都没生效）。现在命令后面加一个 ping，等到 core 的 pong（至多 3 s）再关（`cli.c` 的 `TELL_WAIT_MS`）。
- MSVC 才查出来的两处：`clients.c` 里叫 `small` 的变量（Windows SDK 的宏）；没有变量的 `TRF(out, cap, id)` 展开成空的复合字面量，Release 的编译器直接崩溃（`check-deps.sh` 现在查它）。`tests/windows/push.sh` 改成按 git 的文件表打包：macOS 的 tar 把 `--exclude=./build_*` 当成任意位置匹配，漏掉了 mbedtls 的 `build_info.h`。
- 102windev 和这台 Mac 在同一个家庭网络、同一个出口，它到香港的 UDP 也丢；两边都换到 WS 以后才通（上面的"一次往返都没测到"那条就是为这里加的：原来要 20 s 才换，窗口的配对等不到）。

## 切换环境不在一帧中间做（2026-12-15）

- 从状态栏的菜单切回这台电脑时闪退：菜单在这一帧构建状态栏时被点，`ui_env_switch` 当场换环境，`ui_res_switch` 释放了远程会话的条目（流式追加进来的文字），而这一帧前面已经把这段文字交给 CUI 当可选文字，帧末绘制时读到已释放的内存（ASan：`cui__sel_add`）。现在视图里只登记（`ui_env_switch_soon`、`ui_env_retry_soon`，菜单、环境列表、连不上的对话框、删除当前环境都是），`main.c` 在下一帧构建视图之前（上一帧已经画完）才换（`ui_env_frame_begin`，`ui_env_frame` 也挪到那里）。自测 `ENVSWITCH` 第二次进远程后在那边开一个会话、允许它的请求、等流式回答，再从菜单里按"这台电脑"（帧中间，和点击一样）；改回当场切换时这一步就是那次闪退。
- 同一个主机再配对一次不再多一条环境：core 收到没有 id、但路线（`npf:<平台>:<编号>`、`ssh:…`）已有的 `YC_ENV_SET` 时，改的是那一条（`envs.c`）。

## 换 WS 之后：服务再要一次（2026-12-15）

- 窗口在会话起来时向主机要 YCode 的服务（`npf_service_open`）。会话正好在换 WS（或别的暂时原因）时它会以 `NPF_ESTATE`、超时失败，原来就停在"正在请求"，什么也不会再要（102windev 配对时、orb 里都见过）。现在暂时性的失败 1 s 后在同一个会话上再要，最多 5 次（`link_npf.c` 的 `SVC_TRIES`）；版本不对、不许、没有这个服务仍是最终的。
- orb 的三个网络场景（`tools/orb-e2e.sh`，各自新的窗口数据目录：`ENVSWITCH` 要第一次去那台主机）：会话中途被换到 WS（`NPF_TEST_WS_FILE` 在终端开始时建）后照样把终端的 2 MB、取文件做完；NAT 主机的链路限到每个方向 6 Mbit/s（`tc tbf`）时大传输拥塞但不离开 UDP；主机发出的大于 100 字节的 UDP 被丢（`iptables -m length`）时有一边发现并换到 WS。窗口和主机的 libnpf 在 orb 里都开调试日志。OrbStack 并行建机器偶尔漏一台，脚本再单独建一次。

## 重连：会话还在时服务再要（2026-12-17）

- **问题**：窗口只在 libnpf 报出新会话时要服务。core 关掉一台设备的连接（它 60 s 没取走数据：`REMOTE_DEAD`），辅助进程跟着关掉这台设备的通道，而 libnpf 的会话要空闲 120 s 才判死（`call_transport.c` 的 `idle_timeout_ms`），断网 60–120 s 后它把**同一个会话**修好；窗口收到通道关闭，标成断开，再也不要服务，一直停在“waiting”，只有重开窗口、切换环境或“重试”（新实例、新会话）才恢复。Windows 断网后、手机在后台一分多钟后都是这样。窗口自己关坏通道时（读到的不是帧）还更糟：libnpf 对自己关的通道不回 `channel_closed`，`S.channel` 留着旧的，之后的重试条件永远不成立。
- **现在**（`link_npf.c`）：只要会话还在、没有通道、没有请求在等回答，就在这个会话上再要服务，间隔 0.5 s 起翻倍到 8 s（`SVC_FIRST_MS`、`SVC_MAX_MS`），不限次数；新会话起来时立刻要、间隔从头算。原来“暂时性失败最多 5 次”（`SVC_TRIES`）并进了这一条；`NPF_EUNAVAIL`（主机的辅助进程正在重启）也再要；版本不对、不许仍是最终的。窗口自己关通道时（不是帧、或 `NPF_DEAD` 45 s 一帧都没有，原来这个常量没用上，卡在 STUCK 就一直卡着）关掉这个服务的全部通道并清掉 `S.channel`，再要。收到新通道时如果旧的还没被告知结束，先按结束处理（读取器、压缩上下文是新连接的）。
- **主机**：设备的主通道结束时，辅助进程原来不关自己开的终端、大块、预取通道；一个会话只有 30 条流，同一个会话上重连十来次就用完。现在连接结束时全部关掉（已经结束的返回 `NPF_ENOENT`，没事）。
- **测量**：每次连上，窗口和手机的库在 stderr 记一行 `ycode npf link: up in N ms (session +a, service asked +b, channel +c, hello +d; path …; first|again, K asked again)`，从断开（或开始）算起；会话起来、通道结束、路径变化（`path udp relay -> p2p, N ms after the start`）各记一行。计数 `yc_link_npf_counts_get`（会话、通道、再要、放弃的通道、最后一次的耗时）。
- **会话结束没被看到**（更早就有的毛病，经平台的测试里找到）：libnpf 先报通道结束、再报会话结束，`cb_session` 里 `S.channel_gone = S.channel != 0` 把前一步置的标志冲掉了（那时 `S.channel` 已经是 0）。窗口于是一直以为连着，往没了的通道上发；libnpf 带来新会话时又拿上一次连接的读取器和解压上下文去读新的 hello，读不出就关通道，之后再没人要服务。主机重启、断网后会话结束再连回来，都会停在这里。现在是 `|=`，新通道来时旧的没被告知结束也先按结束处理。
- **主机没打招呼就没了**：辅助进程或那台机器结束时窗口收不到会话结束，libnpf 的会话要等 AnLiu 的空闲上限（120 s），在它上面要服务永远没有回答。现在三次 ping 都没回音（`NPF_DEAD` 45 s，测试里 `YCODE_LINK_PING_MS` 的 3 倍）就关掉通道并结束这个会话（libnpf 补丁 0006 的 `npf_session_end`），libnpf 重新呼叫。
- **马上再试**：libnpf 自己的重连从 1 s 翻倍到 2 分钟，只有地址变了、进程被挂起过才清零（它每 2 s 看一次地址，晚了 10 s 以上的一拍算挂起），这两种情况它自己就处理好了。剩下的是网络断了地址没变（路由器上游、代理、服务器那边），以及经平台时：主机离线时呼叫立刻被拒，退避很快长上去（实测离开 24 s 后下一次在 9–20 s 之后）。直连时每次呼叫要试约 14 s，主机回来时正在试的那次就通了，退避长不上去。所以：
  - `yc_link_npf_kick()`：断着时马上试，会话在就在它上面要服务，不在就 `npf_peer_connect_now`；经平台且这台没登录上平台时用 `npf_network_changed`（信令也在退避）。窗口的“重试”在连接没失败时改成它，不再重建实例（平台的登录、钉住的公钥都留着）；失败了的（登录被拒等）和 SSH 照旧重建。
  - `yc_link_npf_foreground(bool)`：有人在看（窗口有焦点：`main.c` 每帧 `ui_env_focus(cui_window_focused)`；手机应用在前台：库的 `{"op":"foreground","on":…}`，iOS 在 `scenePhase` 变化时发）时，变成在看的那一刻马上试，之后断着时每 15 s（±25 %，`KICK_MS`）试一次。只在有人看时：后台的一大批设备不会一起打平台。手机库另有 `{"op":"reconnect"}`。
  - 每次试记一行 `tried now (…): rc N, libnpf's own retry was in M ms`；计数 `kicks`。
- **UDP 中转不通时直接 WS**（libnpf 补丁 0007）：打洞本来就和中转并行，不挡连接；挡连接的是 UDP 中转绑不上时的串行回退：绑定判死（每个地址 4 次、700 ms 一次）→ 等打洞的一轮（最多 15 s）→ 再绑一次 → 才要 WS，这期间会话没有任何路。现在这次会话里 UDP 中转一次都没通过的（这个网络 UDP 过不去：代理的 TUN、丢 UDP 的网络），判死后直接要 WS；通过过、中途丢了的再绑一次（NAT 换了映射），也不等打洞；自己的难侧打洞占着端口时的等待照旧。代价：WS 上不打洞，这次会话的 P2P 要等 UDP 恢复（`udp_again`，5 分钟）以后。本机回环、平台的 UDP 中转报的端口没人听（没有打洞的一轮）：经 WS 连上 4.0–4.1 s，改前 6.5–6.8 s；有一轮要来时改前还要多等 15 s。
- **对方没了不再当成中转丢数据**（libnpf 补丁 0008）：补丁 0003 的迹象（依赖时静默、有数据在途时对方静默）在对方没打招呼就没了时也会出现（进程结束、机器睡眠、手机应用被杀），原来当成中转的错，整个节点对所有对方都换 WS 10 分钟以上。真实网络里就是这样：一个窗口退出，它的主机此后的会话都走 WS，下一个窗口经 UDP 中转和 WS 的桥接连上要 8.6 s。现在只有这次会话换到 WS；在 WS 上听到对方了（确实是中转丢数据）才记到节点上；没听到就结束的会话把判断扔掉。
- **主机关远程时告诉对方**：core 停辅助进程原来是 `uv_process_kill(SIGTERM)`，在 Windows 上就是 TerminateProcess，辅助进程来不及结束会话，窗口要等 45 s 的 ping 才知道（真实网络里 55 s）。现在 core 给辅助进程一根标准输入的管道（`hostrun.c` 的 `helper_stop`）：关掉它，辅助进程像收到 SIGTERM 一样退出（`npf_stop` 先告诉每个对方），3 s 还没走才强杀。core 自己没了，管道也关，辅助进程同样正常退出。
- **真实网络**（2026-12-17，这台 Mac 经 Clash TUN，102windev 做主机，经 ycc.yai.best；`tmp/real-test.sh`：Mac 用临时数据目录跑 `ycode_clientcheck pair`，主机的命令经 ssh，`YCODE_CHECK_HOST_CMD`）：修前，配对后 8.6 s 才有问候（前一个窗口退出让主机罚了自己，走 UDP 和 WS 的桥接）；主机 `remote disable` 后窗口 24.6 s 才算断、55 s 才结束会话；主机回来后 6 s 内连不上。修后：配对后 3.0 s 连上，走 P2P；主机离开 318 ms 看到；主机回来、发 `reconnect` 后 213 ms 连上，P2P；没有罚。Windows 自己当窗口（桌面）这次没跑：手机库在 Windows 上不构建，窗口和手机用同一份 `link_npf.c`。
- **测出来的**（本机回环，平台 dev TLS）：core 关掉连接、会话还在：约 500 ms 回来（第一次再要服务的间隔）。经平台，主机离开 24 s 再回来：libnpf 自己的下一次在 9.5 s 后，`reconnect` 后 24 ms 连上。直连，主机离开再回来：libnpf 正在试的呼叫约 1 s 内就通，不用催。真实网络（Mac ↔ 102windev、orb 的丢 UDP）还没测。
- **转发进程还没接手就断开的设备**（2026-12-31）：设备连上、又在转发进程（`--remote-host`）打开它到 core 的管道之前断开时，`close_conn` 用了还没设的 `pipe.data`，整个进程崩掉，所有设备都断、等它重启。手机每次连上常有一条很快就放弃的连接，机器忙时就撞上。已修；`YCODE_TEST_HOST_SLOW=<毫秒>`（只给测试）让它的循环每次醒来都晚这么久，`ycode_clientcheck quick` 连上就断八次，`tests/run.sh` 要它只启动过一次；`tests/phone-desk.sh` 也查。
- **测试**：`YCODE_TEST_REMOTE_DROP=<名字>`（只给测试）让 core 在这个名字的远程客户端第一次问候 2 s 后关掉它，一次。`ycode_clientcheck` 还有“主机离开再回来”：`YCODE_CHECK_YCODE`、`YCODE_CHECK_HOST_DATA` 给了时 `remote disable`，等它断开，等 24 s，`remote enable`（经平台时等主机重新在线），发 `reconnect`，要 6 s 内连上（libnpf 自己恰好先连上也算过，输出里写明）。`ycode_clientcheck pair <配对链接> <平台配置> <数据目录>` 走平台做同一件事；`tests/run.sh` 的平台组跑它，要求输出里 libnpf 自己的重试还在 1 s 以后。`tests/run.sh` 的直连组给主机的 core 设成 `clientcheck-drop`；`ycode_clientcheck` 最后用这个名字连上，等到断开、再连上，再发一个命令（新会话出现在列表里）；`run.sh` 要 core 日志有那一行、库的输出有 `again, N asked again`（N ≥ 1）。

## 状态栏的连接方式和往返（2026-12-15）

- 远程环境时，状态栏左下的环境名后面跟一项短的：`UDP 62ms` / `WS 160ms` / `直连 1ms` / `SSH 80ms`（`chrome.c`；超过 300 ms 或连接卡住时是警告色；换了方式时新文字淡入）。数字优先用网络往返，没有时用响应时间。
- 不用 UDP 时卡片里多两行：原因（libnpf 记下的迹象：连上后没有往返、对方没回应、10 s 还没有、中转静默、重传太多）和"几点放弃、几分钟后再试"（`npf_node_info.relay_udp_bad_why` / `_at` 和剩下的时间，窗口换新连接时一起带过去）。每个迹象都按警告记进日志。
- 悬停出卡片（`kit_hover_card_rect`，CUI 新加的 `cui_hover_card_rect`）：完整的方式（"经平台中转，走 UDP"等）、网络往返、响应时间、这次运行里最后一次换方式（时间、从什么换到什么），以及每种方式的说明和两个数字的含义；点击照旧打开环境列表。
- 数据都在窗口的连接层，不经过 core（R5）：`link_npf.c` 每 2 s 从 libnpf 读会话的方式和传输层往返（`npf_session_info.path` / `.srtt_ms`）；响应时间是窗口的 ping 到远程 core 的 pong（`link_npf.c`、`link_ssh.c` 各自测，连上 0.3 s 后先发一次）。`env.c` 的 `ui_env_quality` 合起来并记住最后一次换方式。
- **本机的资源**：`proto/route.h` 的 `yc_res_home_kind`（现在只有 `RK_UPDATE`）列出"这台电脑的"资源种类：窗口向本机 core 订阅（`ui_res_home_hook` → `yc_home_send`），切环境时保留，只收本机 link 带来的（`link.c` 放行它们的 `EV_RES`）；更新的命令也发给本机（`update.c`）。以前在远程环境里显示的是主机那边的更新状态，按钮也会发给主机。
- 测试：单元 `test_res_home`；自测 `ENVSWITCH` 在远程环境里把指针移到环境上、等卡片、截图（`envswitch-card`），打印 `envswitch status path= net= app= card=`；`tests/run.sh` 第 29 组的 SSH 和平台两项检查它。

## 第 3 步之后加的：离线直连、撤销、显示缓存

- **离线直连**：“全部”档、经平台来的设备在问候之后收到 `EV_DIRECT_KEY`（主机的直连密钥、端口、它的局域网 IPv4 地址）；窗口经本机 core 把它存进那个环境（`environments.json` 的 `direct`：`地址们|端口|密钥`）。平台环境断着（或还没连上）满 15 s（`link_npf.c` 的 `BACKUP_AFTER`；只是慢、`STUCK` 的不算：受限速的中转还在送数据时，直连密钥治不了它，2026-12-16 Free 档上传时误切过一次），又有这把密钥时，**在平台旁边**另开一条直连（见下一条）。主机开远程时不限 `--host`，直连才在局域网地址上监听。撤销一台经平台配对的“全部”档设备时主机换直连密钥（辅助进程重启），其余设备下次经平台连上时拿到新的。
- **两条路，平台优先**（2026-12-24）：
  - **原来的毛病**：`env.c` 在 15 s 后停掉平台的 link、改连第一个局域网地址，之后再也不回平台。两台电脑不在同一个局域网时，断线超过 15 s（主机睡眠、重启、网络断一会儿）窗口就一直停在“等待主机…”，只有切走再切回来才好。它还是一条新的 link，连上时不算“重连”（`EV_LINK` 的 `i2` 是 0），资源不重新订阅。
  - **现在**在 link 里（`npf_way`：`WAY_MAIN`、`WAY_BACKUP`）：平台的实例一直在、一直重试；直连是第二个 libnpf 实例（数据目录 `remote/<环境>/npf-direct`），存下的地址（`yc_route_offline`，最多 8 个）同时呼叫，因为主机给的地址里有虚拟网卡的，哪个到得了事先不知道。先有会话的那条拿来用；直连先通时只留应答的那个地址。平台先通就结束直连的实例。
  - **搬回平台**：用着直连时平台的会话起来了，等发出的命令和上传都交给通道（每 0.5 s 看一次），关掉直连的通道，在平台的会话上要服务。先有新的再断旧的，对窗口是一次很短的重连。平台自己的重试最长隔 2 分钟，所以最迟约 2 分钟搬回。
  - 直连那边拒绝（协议不合、不许、撤销）只放弃直连，不把整个连接标成失败：以平台的回答为准。
  - 每个实例自己给通道编号，所以回调带着自己是哪条路，不是正在用的那条的一律不理。
  - 状态栏的环境菜单在没连上时多一项“立即重试连接”（两条路都马上试）。
  - 手机没有用直连后备（`yc_link_npf_backup` 没给）。
  - 测试：`YCODE_LINK_BACKUP_MS` 改等待的时间；`YCODE_SELFTEST_ENVGO_DROP=<文件>` 连上后写这个文件、等断开再连上，`YCODE_SELFTEST_ENVGO_RETURN=<文件>` 再等搬回平台。`tests/run.sh` 第 29 组：直连地址不通、主机离开超过等待时间后自己从平台回来；平台停了走直连、平台回来后搬回。
- **撤销**：除了 core 这边的拒绝和断开，经 libnpf 配对的设备（键 `key:<指纹>`）由辅助进程在 libnpf 里删掉配对行（`npf_pairing_list` 里按 `npf_fp` 找，`npf_pairing_remove`；请求文件 `unpair`）。
- **显示缓存**（第 5 步的一项）：在远程环境里时，窗口把项目、线程、摘要、标记、状态这些列表事件按对象合并成最新的（`yc_hold`）；离开时交给本机 core 存成 `remote/<环境>/cache.bin`（0600，至多 64 MB）。再切过去时先向本机 core 要（`CMD_ENV CACHE_GET` → `EV_ENV_CACHE`），远程 core 问候之前就画出来（连接横条标“显示的是上次看到的内容”），问候完再把它没再发来的项目、线程删掉。身份变更时清掉；移除环境时随文件夹删掉。对话内容不在里面。
- **度量**：见 `docs/testing.md` 的“远程的指标”（`tools/remote-shaper.py`、`YCODE_SELFTEST_REMOTEBENCH`）。

## 测试

`tests/run.sh` 第 29 组（`ONLY=29`）：

| 检查 | 怎么做 |
|---|---|
| bridge | 假 ssh 先打一行 motd 再 `exec ycode --bridge`；wireclient 找到那一行（junk=27）、hello 说 remote/ssh/FULL、机器 id 对得上；远程 `CMD_QUIT` 被拒，core 还在 |
| 档和版本 | wireclient 直连 endpoint 发 `CMD_BRIDGE view`：`CMD_ADD_PROJECT` 收到拒绝的 toast；另一个构建号的远程客户端不让 core retire；协议 5..9 收到固定格式的不兼容 |
| 通知 | 两个远程客户端：都没用过时都发；A 发了命令，B 收到 `EV_NOTIFIER 0` |
| ycoded | 假 ssh 跑 `ycoded --bridge`：加项目、mock agent 跑一轮、答审批、`mock-output.txt` 写出来 |
| 切换环境 | 自测 `YCODE_SELFTEST_ENVSWITCH`：假 ssh 先经 `SSH_ASKPASS` 要密码（窗口的对话框答 `secret`），再跑另一个数据目录上的 bridge；切过去、回本机、再切过去：两边的标签各自恢复，远程打开的文件是那台机器的内容，本机设置两边一样；换之前的通知都收走，点到别的环境的通知不动这边的会话（`envswitch notes`）。截图 `envswitch-askpass`、`envswitch-browse`、`envswitch-remote`、`envswitch-home` |
| 拖进的文件、用系统应用打开、备份副本 | 同一个自测：本机的一个文件当作拖进远程环境的输入框，内容传到那边 core 的 `attachments/<哈希>/upload-test.txt`，附件的路径是那边的；再取那边的 `REMOTE.md`，写进本机数据目录的 `open/`；一份备份的副本存在本机，切走再切回后发回那边；那边一个 1.5 MB 的文件在编辑器里打开（`RK_FILEBODY`） |
| 装构建 | 同一个自测，假 ssh 用 `sh -c` 跑命令、临时 HOME：`ycoded` 被传上去、校验、装进 `~/.ycode/bin/<构建号>/` 并从那里跑 |
| 下载主机的构建 | 同上，本机不用自己的构建：从假的 Release 下载 `.xz`（签名清单）、解开核对、存进 `hostbuilds/<机器>/` 和 `info.json`、删掉别的版本；没有 xz 的主机收到解开的，有 xz 的主机收到 `.xz`（第二次不再下载）；连接卡片的三步和进度 |

| 两个客户端答一个审批 | ycoded 上两个 wireclient：先到的生效，另一个收到“已在另一台设备上答复（a）” |
| 直连（libnpf） | `ycode remote enable` 起主机的 core 和辅助进程（127.0.0.1）；自测切到 `direct:` 环境，同样的标签和设置检查；core 日志有 `connected remote by npf` |
| 加进账号 | `tests/run.sh` 另起一个 `--no-tls` 平台（`core/net` 的 http 只到本机）：第一个主机从设置页在浏览器里登录（`YCODE_SELFTEST_LINK`：自测只打印网页地址，不开浏览器），脚本用平台的 API 以用户身份允许，等到有了所有者；第二个主机在同一台机器上（`YCODE_NPF_HW_INFO`），用 API 取的认领码 `ycode remote claim`，编号和第一个不同、有所有者。截图 `remote-page-link`、`remote-page-linked`。单元：`test_claim_code`、`test_link_web_base` |
| 辅助进程的看护 | `kill -9` 辅助进程：core 再拉一个；`kill -9` core：辅助进程自己退出 |

fuzz 还有 libnpf 自己的：`tools/fuzz.sh` 的目标 `npf`（它的 JSON、帧、控制消息、Noise 握手、证书、DNS、HTTP/WS 头、UDP 信令）。

单元：`test_route`（全部 `CMD_*` 有档、VIEW/FULL/LOCAL 的边界）、`test_hold`、`test_wire_compact`。fuzz：`fuzz_bridge_banner`（两种行）、`fuzz_wire`（含紧凑形式）。

全量：2026-12-14 在第 1 步做完时的快照上跑 `tests/run.sh`：389 项通过、1 项跳过、0 失败。

全量（2026-12-14 晚，上传、备份副本、大文件、取文件、标题栏标志都做完后）：397 项通过、3 项失败。两项是粘贴图片（`thumbs.c` 加上传时留下了重复的转换，把 PNG 冲掉了；已修，单独跑通过），一项是“长请求的卡片放得下 (2)”（负载下窗口改尺寸晚了一帧量到旧尺寸，单独跑两次都通过，和远程无关）。

Linux 上的无界面 core（计划第 0 步要先验证的）：2026-12-13 在 Debian bookworm 容器（OrbStack，arm64）里从源码编 `ycoded` 和 `ycode_wireclient`，经 bridge 加项目、mock agent 跑完一轮、答审批，通过。这是 Linux 上 core 的第一次真实运行。

## 拖进输入框的文件

远程环境里，拖进输入框或从文件管理器粘贴的文件，路径在这台电脑上，那边的 core 和 agent 看不到。`composer.c` 的 `attach_local` 在 `M.env[0]` 非空时不按路径附上，而是交给粘贴的线程（`look/thumbs.c` 的 `ui_upload_submit`，和粘贴图片同一个线程、同一个上限 8 个）读出内容（最多 `YC_ATTACH_MAX` 20 MB，超过时提示“超过 20 MB”），带文件名发 `CMD_ATTACH_IMAGE`（`i1` 2，`s1` 名字）。core 存到 `attachments/<内容哈希>/<名字>`（名字只取最后一段，去掉分隔符、控制字符和开头的点，最多 120 字节），回 `EV_ATTACHED`，输入框按那边的路径附上；PNG 同时出缩略图。上传的文件夹和粘贴的图片一样 30 天后在启动时清掉。读这台电脑自己的文件是 `thumbs.c` 的 R1 例外（不是项目的文件）。文件夹拖进来读不出，提示失败。

## 文件和端口（2026-12-31）

连着远程环境时，侧栏多一行“文件和端口”（命令面板里是“远程环境：文件”“远程环境：端口”），打开是占满主内容区的一页，两个标签：两栏的文件（这台电脑 / 那台电脑）和映射的端口。远程桌面的控制页里也有同样的两个标签，用的是同一份任务和端口。

**为什么这样接**：引擎和两个页面都是 libyremote 的（它的 `docs/`，0.3.0 起文件和端口不需要远程桌面的画面）。YRemote 自己是走桌面节点的凭据，但 SSH 的环境没有那个节点，ycoded 也没有桌面。所以 ycode 让它们走**自己的远程连接**：窗口发 `CMD_TOOLS`、收 `EV_TOOLS`，core 只搬字节，真正读写文件、连端口的是 core 拉起的辅助进程。SSH、直连、经平台（直连或中转），对面是 ycode 还是 ycoded、Mac / Windows / Linux，都是这一条路，也不用打开“允许远程桌面”。

| 文件 | 做什么 |
|---|---|
| `src/proto/msg.h`、`proto/toolflow.c` | `CMD_TOOLS` / `EV_TOOLS`（三条通道：文件的字节、文件操作、端口；每次打开有编号）；每条通道最多有多少字节在路上（纯函数，`test_toolflow`） |
| `src/core/remote/tools.c` | 被连的那头：给每个远程客户端的三条通道接到 `--tools-host`，两边按对方收下的量放行；辅助进程的拉起和重起 |
| `src/desk/tools.c` | `ycode --tools-host` / `ycoded --tools-host`：libyremote 的 `service/user_host.h` |
| `src/client/rtools.c` | 窗口这头：libyremote 的 `yr_tools` 接到连接上；量往返 |
| `src/ui/desk/rtools.c`（`rtools.h`） | 每个环境一份引擎、文件页和端口；页面、侧栏那一行、链接的询问、拖到文件树、传完的提示 |
| `src/ui/desk/deskpage.c` | 远程桌面和“文件和端口”两页谁在显示、怎么收起 |

- **能力**：问候里的 `YC_CAP_TOOLS`。对面没有（旧版本）时页面写“那台电脑上的 YCode 太旧”，点 localhost 链接也这样说，不发任何东西。
- **流量**：文件的窗口按最近一个往返里送到的量定，256 KB 到 4 MB；端口 2 MB，文件操作 256 KB。终端里按一个键不用等在一大段文件后面。经 libnpf 时文件的字节走大块通道，端口的走终端那条，`OPENED`、字节、`CLOSE` 都在同一条上。**主机的大块通道是有东西要发时才开的**：文件的 `OPENED` 就放在它上面，所以窗口收到 `OPENED` 时那条通道一定在（原来放主通道，窗口头几块走了主通道、后几块走大块通道，后发的先到，一个 200 KB 的文件“对不上”，Release 构建里五次有四次）。
- **断了接着传**：任务留在窗口的引擎里，重连后接着要；那边没传完的留着 `.part`，续传前核对已有的部分，传完核对整个文件的 SHA-256。环境之间切换时最多留 4 个环境的引擎，切走的停着，切回来接着传、重新听端口。
- **拖到文件树**：远程项目的树上松手，文件和文件夹传到那个文件夹里（原来把这台电脑的路径交给了那边的 core，结果是一句错误、什么也没传）。同名而内容不同的停下来问，在文件页里答。树的右键菜单有“存到这台电脑的‘下载’”。
- **localhost 链接**（会话、预览里点的，终端里 ⌘ / Ctrl 点的或右键“打开链接”）：没映射过的问一句，映射并打开；映射过的直接打开。同号的端口被这台电脑占着就换一个，1024 以下的从 8000 往上加，都在询问里写明。那边没有程序在听，打开以后 30 s 内发现就说。
- **记住的端口**：这台电脑的设置 `ui.remotePorts`，按环境，每个最多 8 个；从环境目录删掉环境时一起删。只在连着那个环境时听。
- **登记的 SSH 服务器**的终端里的 localhost 链接只提示，不映射（它不是环境）。

### 安全：多开了什么

- 拿到“全部”权限的设备，原来就能在那台电脑上开终端，现在多了两条直接的路：**读写那个账号能读写的所有文件**（不限于项目文件夹；没有回收站以外的删除），**连那台电脑 127.0.0.1 上的端口**。
- 端口只到那台电脑自己的 `localhost`，不能借它去连局域网或互联网；YCode 自己的端口不给连。这边只在 127.0.0.1 和 ::1 上听，局域网里别的机器连不到；但这台电脑上的其他程序和其他用户都能连。
- “只看”的设备两样都没有。拦在三处，前两处在那台电脑上，窗口改了也绕不过去：
  1. `proto/route.c` 的 `yc_cmd_scope`：`CMD_TOOLS` 是“全部”档。连接的档由那台电脑按设备表定（`clients.c`），不是窗口报的；不够档的 `OPEN` 回 `REFUSED`，别的直接丢，到不了辅助进程。
  2. 在线时把权限降下来（`yc_clients_device_scope`）：已经开着的通道立刻关掉（`yc_tools_client_lowered`），之后的走第 1 处。
  3. 窗口自己（`yc_rtools_link`）：知道是“查看”就不问，页面直接写明原因。

  测试：`test_route`（档）、`tests/tools-check.sh`（“查看”档被拒；`TOOLS_ASK_ANYWAY=1` 让客户端假装有权限照样问，那边照样拒绝）、`tests/rtools-ui-check.sh view`（在线时被降档，重连后页面和链接怎么说）。
- **辅助进程以谁的身份跑**：运行那台电脑的 core 的那个账号，和那里的终端、agent 一样，不提权（Windows 上不走远程桌面的 SYSTEM 服务）。所有远程客户端共用一个，由第一条打开的通道拉起。
- **断开后怎么收**：客户端断开或被撤销，它的三条通道马上关，那边连着的端口连接断掉，没传完的文件留成 `.part`；窗口这头停止在本机端口上听，重连后再听。最后一个客户端走后 1 分钟辅助进程自己退出；core 退出时结束它，core 被杀时它读到输入结束也自己退。它中途被杀，core 只在有人再要时重起，60 秒内第 3 次以后先拒绝。
- **没人在屏幕前、锁屏时也能用**（和终端一样）；那台电脑上没有单独关掉它们的开关，要关就把设备改成“查看”或撤销。
- 传了什么、连了哪个端口，那台电脑的 `core.log` 各记一行（路径、字节数、端口），不记内容。

### 测试

- `tests/tools-check.sh [ycode 或 ycoded]`（约 20 s，不开窗口）：窗口的引擎（`tests/toolsclient.c`）对真的 core：文件夹来回、各断开一次接着传、端口、只在本机听、权限、旧版本、辅助进程被杀。
- `tests/rtools-ui-check.sh [构建目录] [截图目录] [ssh npf plat view old light dark]`（并行，约 1 分钟；`plat` 是经本机自己起的平台、只走中转，没有平台的二进制就跳过；它的大文件是 15 MB，因为平台的免费套餐经中转只有前 15 秒不限速，之后 128 kbit/s）：窗口里拖进文件树、60 MB 传到一半断线接着传（等它看有没有进展：60 秒没有新的字节才算失败，忙的电脑上慢不算）、存到“下载”、终端和会话里的链接、没人听、切走切回；只能查看、旧版本、深浅主题的小窗口截图。
- `tests/desk-ui-check.sh` 打开远程桌面里的两个标签。`tests/run.sh` 三个都跑。
- **真的另一台电脑**（2026-12-31，`YCODE_RTOOLS_ONLY=away`）：这台 Mac 的窗口经真的 ssh 连 102windev（Windows，MSVC Debug）和一台 Linux 容器（arm64，`ycoded` Release）：拖进文件夹、拿回来逐字节一样、localhost 链接、没人听、切走切回，都通过；Windows 自己当窗口、直连本机另一份数据目录，同样通过。Linux 当窗口只编译过，没跑。经公网的平台和真实的 NAT 没试（本机的平台只走中转试过）。

## 用系统应用打开

远程环境的文件预览上，“用系统应用打开”发 `CMD_FETCH_FILE`（根、相对路径；VIEW 档也能用，只是读）。那边的 core 在 IO 车道读出（最多 `YC_FETCH_MAX` 64 MB，超过回“超过 64 MB”），`EV_FETCHED` 只回给发起的窗口。窗口在粘贴的线程上写到本机数据目录的 `open/<n>/<名字>`（这次运行第一次写之前清空 `open/`），写完用系统的应用打开。“在 Finder 中显示”远程时一律隐藏（文件树、输入框、Git、bot 页）。

## 登录回调到 localhost

远程环境里，agent 和 MCP 服务的登录跑在那台机器上，登录页最后回到的 `localhost` 是那台机器的。`ui_login_callback_port`（`actions.c`）从登录地址的 `redirect_uri`（编码过的也行）取出本机地址的端口。Codex 的登录菜单在远程时把“ChatGPT，用代码”放第一个；浏览器登录的面板多一行提示：回调到那边的 `localhost:<端口>`，这台的浏览器到不了，把页面最后的地址或代码粘贴下来，或者改用代码登录（粘贴的路本来就有）。MCP 服务的 OAuth（Codex 的 app-server 在那台机器上等回调，没有粘贴的路）提示到那台电脑的浏览器里打开，或先 `ssh -L <端口>:localhost:<端口>` 转发。

## 未保存备份的本地副本

远程环境里编辑器每 2 秒发给那边 core 的备份（`CMD_BACKUP_SAVE`），`park.c` 的 `backup_cmd` 同时经 `ui_env_backup_copy` 发一份给本机 core（`CMD_ENV BACKUP`：环境、那边的文件夹、文件、文字、基准哈希；`i3` 1 是删除）。本机 core 存在 `remote/<环境>/backups/<哈希>.txt`（首行“文件夹 \t 文件 \t 8 位哈希”），每个环境最多 `YC_ENV_BACKUPS` 64 份，满了新的不存（那边的照旧）；删除环境时随整个文件夹删掉。

对账：切到那个环境、连上、项目列表到了以后，窗口要一次本机的副本（`BACKUPS_GET`，每份一条 `EV_ENV_BACKUP`），按文件夹找到那边的根，原样再发给那边的 core。副本只会和这个窗口最后发出的一样新，所以覆盖是安全的；同一个文件另一台客户端后来改的未保存内容会被盖掉（少见，接受）。保存或撤销回磁盘内容时两边一起删。

## 1 MB 以上的文件

本机的编辑器自己读或映射 1 MB 以上的文件（`park.c` 的 `load_large`）。远程时改要 `RK_FILEBODY`（根、路径）：那边的 core 在 IO 车道读出整个文件，最多 `YC_FETCH_MAX` 64 MB，不进 core 的结果缓存；编辑器 `ui_res_take` 拿走字节，照常可编辑、保存（`CMD_SAVE_FILE`）。超过 64 MB 的提示“暂时还不能打开”（按 1 MB 一块的只读 range 资源还没做）。图片预览本来就是 core 的 `RK_IMAGE` 解码后发像素，远程不用改。

## 标题栏的环境标志

状态栏最左边是环境选择（2026-12-14 起，原来标题栏的环境标志去掉了：一个入口只出现一次）：一直显示，这台电脑上是“本机”（Local），远程环境是它的名字（最多 40 字节，栏窄时再截短，强调色）和向上的箭头；点开向上弹出菜单（`envview.c` 的 `ui_env_menu`，260 宽，菜单自己会滚动）：这台电脑、每个环境（当前的打勾，右边是怎么连的：SSH、直连、平台）、“连接到远程…”。后面才是项目和文件的面包屑。自测 `YCODE_SELFTEST_ENVSWITCH` 最后打开它截图 `envswitch-menu`。

## 客户端到 core 的上传

经 libnpf 时，窗口发的一条命令编码后超过 `YC_CH_BULK_FROM`（64 KB，保存、拖进的文件、长粘贴），而且 core 的 hello 选了 `YC_CAP_UPLOAD`、主机已经开了大块通道：`link_npf.c` 把整帧包成 `CMD_UPLOAD`（`seq` 编号，`blob` 原帧）放到大块通道，主通道上原位置只发 `CMD_UPLOADED`（同一编号）。主机的辅助进程把设备在大块通道上发的也转给 core（记录的通道号照旧）。core（`clients.c`）收下上传（每个连接最多 `YC_UPLOADS` 16 份、`YC_UPLOAD_BYTES` 160 MB，满了丢最旧的）；读到 `CMD_UPLOADED` 时上传在就解出原命令照常执行（档位照原命令判），不在就等：主通道后面的字节先存着（最多 `YC_UPLOAD_HELD` 32 MB，超过断开），上传到了执行它再接着读；`YC_UPLOAD_WAIT` 60 s 里一点也没收到（从它最后收到的字节算：受限速的中转上 1 MB 要 70 s，2026-12-16 按读到命令时算被误丢过）就丢掉这条命令，给发起的窗口一条提示，后面的照常。这样大内容不挡后面的小命令的字节（终端的确认、订阅），命令仍按发出的顺序执行。SSH 只有一条流，不分。

测试：直连的自测在 1.5 MB 文件把大块通道打开以后，拖进一个 200 KB 的本机文件；`YCODE_UPLOAD_LATE=1` 让上传的字节等到下一次 ping 才发，主机的 core 日志里有“upload N waited for”，附件照样到。`YCODE_UPLOAD_LATE=1,drop` 再让第二份上传根本不发：主机的 core（`YCODE_UPLOAD_WAIT=20`）20 s 后放弃那条命令、日志里有“upload 2 not here after 20 s”，窗口收到提示，后面的命令照常。

## 安全底线的断言

计划第 9 批“安全底线”逐条在 `tests/run.sh` 第 29 组里断言：

- 主机的辅助进程启动后用 libnpf 自己的 `npf_config_get`、`npf_resource_list` 读出生效的设置，记一行 `in effect hosted_trust=… remote_admin=… published=N (…)`；平台模式下必须是 `hosted_trust=0 remote_admin=off published=1 (ycode/…)`。
- 日志里没有秘密和正文：账号口令、分享码、直连密钥（`host.json` 的 `psk`）、自测发过的文件内容和备份文字，在主机和客户端的 `*.log`、平台的日志、窗口的输出里都找不到。
- 移除环境：本机 core 删掉 `remote/<环境>/`（显示缓存、备份副本随之没了）。
- 被撤销：core 不再只是断开，先回固定形式的 `EV_HELLO`（`i1` 0，`s1` `{"revoked":true}`），两种 link 都记成状态 `revoked`、不再重试；窗口（`env.c` 的 `ui_env_frame`）清掉那个环境的显示缓存、丢掉已显示的内容，迟到的缓存不再画、切走时也不再存，直到那台机器重新放行（`ui_env_hello`）。连接失败的提示是“那台机器不再让这台设备连接”。经 libnpf 时设备被撤销后配对也删了，libnpf 在会话层就拒绝（状态 `refused`），到不了 core。

## 还没做

本仓库里第 0–3 步和第 5 步的显示缓存都做完了，“远程时行为不同的”表除大文件外全部做完。剩下的：

- **要真机或别的系统**：两台机器在局域网里用直连模式连上、跑一轮、断网恢复；从 Mac 连一台 Linux 跑一轮真实 agent、开终端、看 diff、拔网线再插回；Windows 当客户端（`ssh.exe`、askpass 要 `.exe`）。都没跑过（限速转发器下的数字见 `docs/testing.md` 的 REMOTEBENCH）。
- **第 4 步，在平台仓库里**：做了套餐和额度（Free 档 128 kbit/s，头 15 s 不限、之后 10 s 内降下来）、中转服务器（按套餐和地区、主机测量、账号选择）、真实部署（ycc.yai.best）、公开仓库和发版；NAT 探测和打洞在[第 16 批](plans/16-punch.md)做完。还没做：UDP 信令、多个信令服务器。打洞还差一项实测：在正式平台上跑一天，把直连比例和从接通到直连的 P50 / P95（控制台的“打洞”页）写进这里。2026-12-18 从测试平台的 134 条呼叫记录算过一次：24 小时内打洞的 91 次里 67 次直连（74%），占全部接通的 54%。
- **第 5 步按实测决定**：预取通道、前缀增量、预置字典。要先有“流式文字为主”的会话字节数作开和关的对比，没有收益的不做。
- **计划里放在“之后”的**：64 MB 以上的文件按 1 MB 一块的只读 range 资源（要给文本库加按需取块的模式；现在提示“暂时还不能打开”）；设置页的设备名单还没显示 libnpf 的配对行本身。

## 远程桌面（第 19 批）

设计在 [`design/remote/desktop.md`](design/remote/desktop.md)，计划在 [`plans/19-desktop.md`](plans/19-desktop.md)。引擎和控制页是 `third_party/libyremote`（YRemote 拆出来的库）。

| 文件 | 做什么 |
|---|---|
| `src/core/remote/desk.c` | `<数据目录>/desk/desk.json`（0600：`allow`、`port`（默认 47392）、`psk`）；开着时拉起、看着 `ycode --desk-agent`（1 s 后重起，60 s 内第 3 次停，原因进 `RK_DESK.why`）；`CMD_DESK_OPEN` → 向 agent 要一张凭据 → `EV_DESK` 只回给发起的客户端；`CMD_DESK`（LOCAL：ALLOW 写 desk.json，DROP 断开所有）；`RK_DESK` |
| `src/desk/agent.c` | `ycode --desk-agent`：libyremote 的 `service/granted.h`（`yr_granted_run`），节点身份在 `desk/node/`，日志 `desk/desk-agent.log`；`yr_ident` 是 `ycode-desk` |
| libyremote `proto/grant.h` | 凭据表（8 张，一次性，60 s，绑定 libnpf 的公钥或直连时任意）、core ↔ agent 的三种消息（ask、give、viewers），fuzz `fuzz_grant` |
| libyremote `host/host.h` | `grant_only`（只认凭据：不看 owner、信任、访问密码、decide）、`yr_host_grant`；hello 的 `auth.kind = "grant"` |

- **core 和 agent 之间**是 agent 的标准输入和输出，一行一条 JSON，每行最多 `YR_GRANT_MSG_MAX`（4096）字节，超长的整行丢掉。core 同时最多 8 个没答的请求（再来回 `core-desk-busy`），20 s 没答回 `core-desk-timeout`。读过的缓冲清零（凭据经过它）。
- **权限上限**：`CMD_DESK_OPEN` 是 VIEW 档；VIEW 的连接只拿到“看”（1），FULL 和本机窗口拿到想要的：没写就是 63，“翻磁盘、传文件”（64，`YR_PERM_FS`）和“映射端口”（256，`YR_PERM_FWD`，只通到那台电脑自己，不进它的局域网）点名才给（2026-12-31；文件是手机在用；端口这一位还没有界面用它，桌面窗口的端口走上面的“文件和端口”）。`RK_DESK` 的 `perms` 是这台主机最多能给的；没有这一项的是旧版本。装着的系统服务是旧版本、不认识这两位时（回来的权限只剩“看”），core 去掉它们再问一次，记住，`perms` 从 383 变成 63；只要文件或只要端口的那次回 `core-desk-files-old`、`core-desk-ports-old`。
- **凭据不进日志**：core 和 agent 都只记“谁要了、成没成”，测试断言日志里没有 token。
- **直连**：give 里是端口和 psk，客户端用连这个环境时的地址。
- **平台**（2026-12-22）：`remote/platform.json`（本机远程主机所在的平台）有，core 就取它的 `yremote` 型号配置（`<网页地址>/.well-known/ycode-platform.json?model=yremote`，平台 CONTRACT 4b），存成 `desk/platform.json`，再重起 agent；agent 以 `yremote` 型号登记、拿到编号。give 里多了 `number` 和 `code`。没取到时自己再试（2026-12-29，`yc_desk_platform_wait`）：连不上、出错是 1 min 起逐次加倍到 1 h；平台答了但没有 `yremote` 配置（太旧）是 1 h 后；开关远程桌面、设平台、core 重启时立刻取。取到以后不再问平台。测试：`tests/desk-service-check.sh`（有没有服务两种都测，要平台的二进制，约 30 s，`tests/run.sh` 会跑，没有就跳过；Windows 的管道和权限不在里面）。
  - **桌面节点归到这台电脑所在的账号**（2026-12-23，用户定：中转要算在自己的套餐里）。desk agent 每次号码、在线、账号有变就说一行 `{"msg":"node"}`；core 发现它在线、没有账号，而远程主机已经在账号里（`hostrun.c` 每 2 s 读的 `host-status.json`，`yc_desk_host_owned`），就经 helper（`host.c` 的 `claim_desk` 请求）向平台要一个领取码（`claim_new`，平台的 `CONTRACT.md` 4b），用 `{"msg":"claim"}` 交给 agent，agent 拿它登录（`account_login`，`#claim`）。领取码绑定桌面节点的号码：平台只认那个号码的节点用自己的密钥来登录，别人看到也没用；码不进日志。没成就 60 s 后再试，逐次加倍到 10 min；平台太旧（`unsupported_type`）1 小时后再试。主机换账号或退出，平台把它的桌面节点一起移出，之后重新认领。
  - 归了账号的节点：中转记在账号的 yremote 型号下、按套餐限速；一台电脑一个，不占 `max_hosts`，不出现在设备列表和用户页面里（管理台能看到 `kind` 和 `of`）。设置页“状态”那一行写明现在算谁的（`remoteview.c` 的 `desk_way`）。
  - `code`：归了账号时是**一次性分享码**（只用一次、60 s、不留配对）。没归账号时（主机没登录、平台太旧），或者 Windows 服务模式（服务的管道开不了分享码），是**桌面节点的配对密码**：每次要凭据时换一个（60 s 内的几次共用），没人在看、最后一张凭据也过期后换成谁都不知道的密码，并删掉 libnpf 的配对（`npf_pairing_remove(0)`）。两种情况进来都仍然要凭据（`grant_only`）。
  - **掉线后自己回来**（`deskui.c` 的 `again_check`）：凭据只能用一次，引擎自己重连进不去。连上过的会话断了 8 s 没恢复，或者因为凭据用过被拒，窗口就再要一张凭据重新打开，画面留着最后一帧；间隔 10、20、40、60 s，最多 6 次，之后显示原因。对方主动断开的不重连。
  - **撤销设备时换桌面的直连密钥**（2026-12-23，用户定）：每张凭据都带着桌面的端口和密钥，所以撤销任何一台设备（`devices.c`，不分档）都调 `yc_desk_rekey`：`desk.json` 里换新密钥（允许与否、端口不变），agent 重启。重启会断开所有正在进行的远控，被撤销的那台也就立刻看不到了，之后要不到凭据；其他设备收到“稍后回来”（`YR_BYE_UPDATE`），按上一条自己恢复。Windows 服务模式的密钥是服务自己的：core 经凭据管道发 `{"msg":"rekey"}`（没连上就等连上再发），会话进程在服务的目录里放一个 `rekey` 标记，服务看到后删掉旧密钥、原地重新起来（`yr_conf_rekey_ask` / `_take`）。测试：`tests/desk-check.sh`；服务的那半在 YRemote 的 `tools/lab/service-check.sh`，102windev 上也跑过（旧密钥连不上，新密钥能连；没有装成系统服务跑，用的是 lab 的服务）。
  - 测试：`tests/desk-account-check.sh`（本机回环上自己起一个平台，约 60 s，不在 `tests/run.sh` 里；没有平台的二进制就跳过）：认领、`kind` 和 `of`、日志里没有码、窗口只走中转用分享码出画面、杀掉 agent 后自己恢复（实测 8.5 s）、中转字节记在账号的 yremote 下、设置页截图。旧版平台上得到 `unsupported_type`，照旧用配对密码。
  - 实测（2026-12-22，Mac 本机，测试平台 ycc.yai.best）：桌面节点登记为 171694613，lab 的查看端凭号码 + 密码 + 凭据进来，P2P、往返约 10 ms、解出画面；60 s 后同样的密码和凭据被拒（`pairing failed (wrong password)`）。脚本 `tests/desk-platform-check.sh`（要网络，约 90 s，不在 `tests/run.sh` 里；每跑一次在测试平台上多两台测试设备，末尾打印号码；用编出来的序列号，不和本机真正的 YCode 抢号）。`RELAYS=1`：查看端只走中转，实测经 UDP 中转（`udp-relay`）解出画面（2026-12-22）。限速的中转（不属于任何账号的节点按哪一档）没量。
- 测试：`tests/desk-check.sh`（`tests/run.sh` 跑）：core 带测试画面源（`YCODE_DESK_TEST_SOURCE=1`）拉起 agent，`ycode_wireclient` 要凭据，YRemote 的 `yremote-lab view --psk --grant` 用它解出画面（lab 在旁边的 `../yremote`，从工作树里跑时找主目录旁边的，也可以用脚本的参数给）；同一张再用、不带、VIEW 档、关掉开关各一项。整遍都带着 `YREMOTE_TEST_OPEN_SLOW=150`：通道开了以后 150 ms 才登记它归谁，控制端最先说的话都落在这段里（见下一条）。
- **通道刚开时控制端说的话**（libyremote 0.2.2，2026-12-31）：libnpf 从通道一有就在它自己的线程上交字节，被控端登记“这条通道归谁”在另一个线程、稍晚一点，中间到的原来直接丢掉。手机点“文件”偶尔一直转圈就是它（列目录是通道一开就发的第一句）；主通道、输入通道同样写法，画面的第一个关键帧也可能送进还没有的流。现在开通道期间到的先按顺序留着，登记好以后先交这些（`host/early.h`，每条通道 256 KB，只对放进来的控制端，通道没了就释放，没权限的丢掉）。

### 窗口这边（D4b）

| 文件 | 做什么 |
|---|---|
| `src/ui/desk/deskui.c` | libyremote 的 `yr_desk`（控制页）在 ycode 里：`RK_DESK` 决定侧栏的“打开远程桌面”那一行出不出现、能不能打开（没有区标题，2026-12-24 用户要求）；连上后换成会话的一行；打开时向当前环境的 core 发 `CMD_DESK_OPEN`，`EV_DESK` 来了按环境的路线拼出查看端的配置（平台：环境所在平台的配置 + 号码 + 配对码；直连：环境的地址 + give 的端口和 psk；平台环境退回它的离线直连地址），交给 `yr_desk_open`；`yr_desk_host` 的钩子：标题用环境名、`renew`（重开、另一块屏、走中转）再要一张凭据 |
| `src/ui/layout/presets.c` | 三种布局的侧栏都多一行（`desk_list`，在 Bots 上面）和一个 split（`ui_desk_split`：控制页 `over` 盖在主内容上，主内容淡出；终端在它下面照旧） |
| `src/ui/desk/deskui_none.c` | 没有 libyremote 的构建：什么都不做，那一行不出现 |
| `src/core/term/termhost.c` | `YC_ROOT_HOME`（-1）：主目录的终端，控制页在前面时 `ui_term_root()` 给它；没有运行配置，不随项目回收 |

- **画面的高度**：控制页按 `ui_main_card_h`（`chrome.c` 的终端 split 算出的主卡片高度）建，不用自己盒子上一帧的高度：画面的盒子会把父级撑大，一帧比一帧高（第一次做时状态栏被挤出窗口）。
- **回到会话**（2026-12-24）：标题栏最右边的 ×（库的 `yr_desk_host.leave`，第 2 版的钩子）收起控制页，连接保留；在侧栏点会话、新会话、项目、文件或改动，前进后退，点系统通知，也都先收起它（`ui_desk_leave`，在 `ui_select_thread`、`ui_show_draft`、`ui_tab_open_file`、`ui_tab_open_diff` 这几个入口里；新加的“去看主内容”的入口要照做）。控制页在前面时，选中的底色在远程桌面那一行上，会话行不画选中。侧栏里不再有“回到会话”一行。
- **圆角**：控制页的底是 `KIT_RADIUS_CARD`，但标题栏的线、深色的底和画面本身是按矩形裁的，所以 `paint_corners` 在四角盖一层窗口的底色（一圈内缘是圆角的边框，只有四角露在裁剪区里）。
- **键盘**：`main.c` 装了 CUI 的 key hook（`ui_desk_key`），画面拿着键盘时先给库；⌃⌥⌘ 交回本机（库里）。⌘⇧D（`UI_K_DESK`，可在设置里改）在控制页和会话之间来回，命令面板有同一项。
- **凭据不绑公钥**：查看端的 libnpf 节点在 `yr_viewer_open` 里才建，要凭据时还不知道它的公钥，`CMD_DESK_OPEN` 的 s1 现在是空（任何公钥）。凭据只经这个环境自己的加密连接交给这个窗口，一次性、60 s。
- **收到的文件**落在这台电脑的“下载”（库的默认）。
- **传文件的进程**（libyremote `4d48a37`，2026-12-24）：被控端的文件和剪贴板里的图片、文件由单独的进程 `ycode --user-host` 收发（`yc_desk_user_host_main`，引擎自己起，没人连着 1 分钟后退出；Windows 服务模式下它用登录用户的权限，不是 SYSTEM）。`yr_ident.user_host` 必须是 1，否则引擎不再提供文件。`tests/desk-check.sh` 发一个文件查它。
- **第二块屏点不动**（2026-12-24 修好，libyremote `c3a9263`）：画面部件发出的位置一直写着第 0 块屏，看着别的屏时鼠标、滚轮都落在第一块上。现在由库填正在看的那块。改的是看的一方，被控的电脑不用更新（有镜像屏的 Mac 除外）。检查在 YRemote：`tools/lab/displays-check.sh`、`point-check.sh`。
- **翻到新的一页**（2026-12-25，libyremote `3d6eaa1`、libnpf `2d6ec59`）：静止之后整屏换内容时，先发一张粗的、随后变清楚，不再卡住几秒；Windows 被控端（Intel）的编码器会跟着新的码率走。改的主要是被控的一方，被控的电脑要更新。做法和实测在 YRemote 的 `docs/design/video.md`、`docs/lab.md`，检查是 `tools/lab/page-check.sh`。
- **画面发灰、字软、不跟手**（2027-01-02，libyremote 0.3.2）：和 UU 摆在一起差很多，原因是四件事。Mac 发的是显示器自己的色值，NVIDIA 上白色停在 235；画面落在半个像素上；ycode 没开低延迟上屏（解码完要再等 27 ms）；Mac 的编码器里最多排着 5 帧。现在颜色两边都写明，画面落在整像素上，低延迟由库在画面摆在前面时自己开、离开就关（窗口这边不用管，`yr_desk_frame` 每帧照调就行），编码器里最多 2 帧。详情卡多了“画面 … · 1:1”和“解码到上屏”。两边都要更新：颜色和排队在被控的 Mac，另外两件在看的一方。NVIDIA 上还没看过。做法和数字在 YRemote 的 `docs/plans/16-beside-uu.md`、`docs/lab.md` 最后一节。
- **绕开 VPN 的钩子**（同一版）：库的钩子原来只数自己的平台节点，ycode 的远程画面一关就数成 0，之后 ycode 自己的连接重开的 socket 会走进 VPN 的隧道，打洞全失败。现在只有“开着的全是只直连的节点”时才走系统路由。`desk-agent.log` 里也多了每次连接的 NAT、走哪块网卡、每轮打洞的策略。
- **被控电脑的分辨率**（2026-12-24）：默认跟随那台电脑自己的设置，YCode 不改它；控制中心“显示”里的“分辨率”可以给正在看的那块另选一个，只在远控期间有效，断开后还原。按电脑和显示器记在这台电脑的设置 `ui.desktopResolutions` 里，下次连上再用。两边都要新版本。做法在 YRemote 的 `docs/design/video.md`。
- **文件和端口两个标签**（2026-12-31）：走 ycode 自己的连接（`yr_desk_host.tools`，上面的“文件和端口”），不用桌面的凭据。手机不走这条：它的文件页用凭据里点了名的那一位（64，`docs/mobile.md` 的“远程桌面和文件”）。两条路对权限的规矩一样：“只看”的设备都不给文件和端口，“全部”的才给。
- **库里有、ycode 没开的功能**：远程桌面里的终端、截图录像、重启关机（`YR_DESK_F_TERM` … `_POWER`）。它们要的权限（`YR_PERM_TOOLS`）不在凭据的 63 里，要开先定被控端怎么授权；终端 ycode 在这个环境里本来就有。文件和端口映射这两位（64、256）2026-12-31 起点名就给。
- **被控时屏幕上有标记**：新版引擎在被控电脑的屏幕顶边显示一小条“谁正在操作”，点开可以收回权限或断开；用测试画面源时不显示。
- 测试：`tests/desk-ui-check.sh`（`tests/run.sh` 跑 A、C 两种布局）：主机的数据目录开远程、允许远程桌面（测试画面源），窗口的自测 `YCODE_SELFTEST_DESK=direct:…` 切过去、打开、画面 live、终端 `pwd` 是主目录、点 × 回会话、再打开、选会话直接回去、切回本机会话结束；截图 `desk-section`、`desk-page`、`desk-terminal`、`desk-back`。`DESK_LAYOUT=2` 是工作台，`YCODE_WINDOW=1100x600` 小窗口（都看过）。

### 被控端的窗口（D5）

- **设置 › 设备与远程 › 本机作为主机**多一组“远程桌面”（`views/remoteview.c` 的 `desk_section`）：允许的开关（`CMD_DESK ALLOW`，本机的 core）、状态（就绪、启动中、没能启动和原因）、macOS 上屏幕录制和辅助功能（按钮打开“权限”页）、正在看本机的设备和“断开所有”（`CMD_DESK DROP`）。
- **desk agent 只在远程开着时跑**：`RK_DESK` 多了 `host`；远程关着时开关下面写明要先打开“让其他设备连到这台电脑”，core 不发凭据（`core-desk-off`）。`hostrun.c` 每次改远程都叫 `yc_desk_host_changed`。
- **“正被查看”在状态栏**：当前环境是本机、有人在看时，状态栏右边一项（警告色）“本机桌面正被 N 台查看”，点开是谁、只看还是控制、“断开所有”。设计里写的是窗口顶上的横幅：ycode 的横幅是盖在画面上的、不能点，而在顶上加一条会挤动整个布局的高度计算，所以先放状态栏（一直看得见，可以点）。当前环境是别的电脑时它不显示（那时的资源是那台的），但**托盘**一直有：菜单第一项“● 本机桌面正被 N 台查看”，下面“断开所有”（core 在看的人变了时给托盘发 `EV_DESK_VIEWED`；`tests/desk-check.sh` 用托盘的测试模式查）。
- **测试**：`tests/desk-host-check.sh`（`tests/run.sh` 跑）：窗口用自己进程的 core（`YCODE_LINK=socket`：desk agent 只在独立的 core 旁边跑）、远程开着、允许远程桌面；自测 `YCODE_SELFTEST_DESKHOST` 截设置页，等外面的查看端（这里向那个 core 要凭据，YRemote 的 lab 连）出现在状态栏，截图、打开菜单、断开所有。
- **真实的两台机器**（2026-12-22）：102windev（Windows，Debug 构建，一个测试数据目录：远程开、允许远程桌面，core 用计划任务 `/it` 在控制台会话里起，给这个 exe 临时加了一条入站 UDP 的防火墙规则，测完删了）当被控端，这台 Mac 的窗口当控制端：`DESK_TARGET=direct:192.168.1.33:<端口>:<密钥> tests/desk-ui-check.sh`（另一台机器时跳过主目录终端那一步）。局域网直连，3.4 s 出画面，DXGI 截屏、HEVC 1920×1080；截图里是那台 Windows 的真实桌面。Windows 上 Debug 构建空闲时：core 26 MB、`--remote-host` 17 MB、`--desk-agent` 46 MB（任务管理器的“内存”）。
- **Windows 构建**：MSVC 编过（102windev）；`tools/check-cross.sh` 带上 libyremote 的头文件和 `YC_HAVE_DESK`。
  发布包用 MinGW 交叉编译，和 MSVC 是两套头文件：2026-12-23 发版前才发现 libyremote 在 MinGW 下编不过（`codecapi.h` 的 GUID 在 C 里要自己定义，`IDC_*` 要转型），已修；改到 libyremote 的 Windows 代码后跑 `tools/package-windows.sh`，CI 的 windows 任务也会查。
- **Linux 构建不带 libyremote**（`YCODE_DESK` 在 Linux 上默认关）：它没有 Linux 的截屏、编解码、注入。那里的窗口用 `ui/desk/deskui_none.c`，侧栏没有远程桌面，命令面板和菜单里也没有这条命令（`ui_desk_can_toggle`）。

### Windows 的服务模式（D6）

| 文件 | 做什么 |
|---|---|
| `src/desk/service.c` | `ycode --service`（服务 `ycode-desk`，SYSTEM，libyremote 的 `yr_service_run`：桌面节点、给会话进程的管道）；`ycode --agent --dir --pipe`（它在控制台会话里起的会话进程：`yr_granted_run` 经服务的管道，凭据走自己的管道 `ycode-desk-grants`）；`--desk-service-install` / `-uninstall`（管理员：`%ProgramData%\ycode\desk` 锁给 SYSTEM 和管理员，从用户的 `desk/` 拷端口和平台的 yremote 配置，装服务和防火墙规则；卸载时留着目录，下次同一个身份）。服务和会话进程的 stderr 在那个目录的 `service.log`、`session.log` |
| `src/core/remote/desk.c` | 服务装着（`yr_svc_installed`）时不起自己的 agent，连会话进程的管道（`\\.\pipe\ycode-desk-grants`，2 s 重试），连上先写一行 hello；`CMD_DESK INSTALL / UNINSTALL` 在 BULK 车道上以管理员再跑本程序（UAC），结果是给发起窗口的提示；`RK_DESK` 多了 `service`、`service_can`、`service_old`、`admin_busy` |
| `src/desk/platpipe.c`、`platcfg.c` | 服务模式下平台配置怎么进服务的目录：会话进程的第二个管道 `ycode-desk-platform`（谁在问、多长），和收不收、写到哪、起不来怎么退回（`test_desk_platform`） |
| 设置页 | Windows 上“系统服务”一行：安装… / 卸载… |
| libyremote | `service/granted.h` 的 `pipe`、`grants_pipe`：凭据管道只认管理员或 SYSTEM，**在读到第一个字节之后才查**（Windows 的命名管道要先读过才能模拟客户端），查过了才开写线程；`ipc_win.c` 的管理员检查：没提权的管理员的 linked token（SYSTEM 读到的是主令牌）先 Duplicate 再查（原来永远不是管理员） |

- **平台的配置**（2026-12-29）：服务只读自己目录里的 `platform.json`，那个目录只有 SYSTEM 和管理员能写。原来只在安装时拷一次，而且装着服务时 core 不去取，所以平台升级或换平台后要重装。现在：
  - 装没装服务，core 都照样取 `yremote` 配置，存在自己的 `desk/platform.json`；装着服务时，连上会话进程后把它整份递过去（`YC_DESK_PLATFORM_PIPE`：4 字节长度 + 内容，回一个字节）。同一份配置得到答复后，这个 core 不再递。
  - **对方当外部输入**：读到前 4 个字节后先查身份（管理员或 SYSTEM，和凭据管道同一条规则；别的用户一律拒绝），最多 64 KB，每个连接最多 5 s、一次一个，内容要能解析、型号是 `yremote`、带型号凭证（`yc_platform_parse_desk`，`fuzz_platform`）。解析在会话进程里，不在服务进程里。换平台不给任何人进来的路：主机只认凭据，而能连这个管道的程序本来就能要凭据。
  - 收下后 core 发 `rekey`，服务原地重新起来（直连密钥也换新，正在看的断开后自己回来）。
  - **起不来就退回**：原来的那份留作 `platform.prev`，新配置起来了才删；libnpf 起不来就换回原来的，坏的那份改名 `platform.refused`，不再收第二次（重装服务会清掉）。
  - 服务的程序不跟着应用更新（下一条）：这个版本之前装的服务没有这个管道，要重装一次，以后就不用了。
- **旧服务要重装一次，设置里写明**（2026-12-29，`desk.c` 的 `ol_*`）：“系统服务（Windows）”一行的说明换成“旧版本的 YCode 装的，需要重新安装一次”，多一个“重新安装…”按钮（就是再跑一次 `--desk-service-install`：程序换掉、服务重启，身份和目录不变）。
  - 怎么认：会话进程先建平台配置的管道、再建凭据的管道，两个一样长寿。所以**凭据管道连着，而平台配置的管道连着三次（每秒一次，同一条连接上）都不存在**，就是旧版本。只看一次不行：Windows 的命名管道在两个客户之间会短暂不存在，会话进程退出时也是。
  - 服务停着、正在起、正在重启时凭据管道连不上，什么也不判断；已经认出来的保留到下次连上再看。结果在 `RK_DESK` 的 `service_old`。远程桌面没打开时 core 不连服务，也就不显示。
  - 测试：`tests/desk-old-service-check.sh`（不要平台，约 40 s，`tests/run.sh` 会跑）；`SHOTS=<目录>` 另外截中英文的设置页。
- **服务运行的程序**（libyremote `4d48a37`，2026-12-24）：服务以 SYSTEM 运行，普通用户能改的程序不能当服务。ycode 装在用户自己的目录里时，安装服务会把 `ycode.exe` 复制到 `%ProgramFiles%\YCode`（`yr_prog_install`；已经在只有管理员能改的地方就直接用），防火墙规则跟着它；卸载时删掉。**应用更新不会更新这份副本**：要服务用新版，卸载再安装（或者以管理员再跑一次 `--desk-service-install`）。2026-12-29 在 102windev 上装过、就地换过、卸载过；就地换过以后，旧程序叫 `ycode.exe.old`，要到重启才删（卸载也不带走它和 `%ProgramFiles%\YCode`）。
- **实测（2026-12-22，102windev）**：ssh 里以管理员装上服务（`sc query` RUNNING，会话进程在 Console 会话），用户会话的 core 连上凭据管道；这台 Mac 的窗口直连过去看、操作；中途在那台机器上锁屏（计划任务 `/it` 跑 `LockWorkStation`）：DXGI 换到 Winlogon 桌面，ycode 里看到的是那台的锁屏画面（截图），会话一直 live。然后卸载、删掉测试的数据目录、计划任务和防火墙规则。**102windev 测完停在锁屏**（远程解不开，要人到那台机器上解锁）。
- **实测（2026-12-29，102windev）**：平台（`ycode-platform` 的 Windows 构建，dev TLS）、取配置的网页都在那台机器的回环上，core 用没提权的用户在控制台会话里跑，单独的数据目录。
  - 第 12 项之前的版本装成服务：core 连上后几秒内认出是旧的，设置页截图里有提示和按钮；用新版本就地重装，约 8 s 内提示消失。
  - 平台先没有 `yremote` 配置，服务照常直连；换成有的以后，core 下一次取到就递给服务，服务自己重新起来，在平台上登记（`enroll: … model yremote`），没有重装。
  - `LOCAL SERVICE`（不是管理员）递一份别的有效配置：被拒，`platform.json` 不变；没提权的管理员递正在用的那份：回 `S`。
  - 连着重启服务 4 次、停 5 s 再起：每次都重新连上，没有误报成旧的。
  - 测完卸载，服务、防火墙规则、计划任务、测试数据都删了，和测试前的快照一致。没有锁屏，也没有从别的机器连进来看。界面里的两个按钮（要在那台机器上点 UAC）没点过，重装是经 ssh 以管理员跑同一条命令。
- 没做：会话进程在“以用户身份 / 安全桌面时换 SYSTEM”的两种之间换（YRemote 的 `agent_as_user`）；现在一直是 SYSTEM，锁屏、UAC 都能看。服务模式下配对密码换了，但 libnpf 的配对经服务的管道删不掉（`yr_node_pairings_clear` 经管道不支持）：进来仍然要凭据。
