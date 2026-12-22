# 已知问题和剩余缺口

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 已知问题

**已知问题（已记录，待修；设计和顺序见 `research/ycode-root与会话草稿设计.html`）**
- `cui_tests` 的 6 条下拉选择失败（见上面“构建与测试”）。
- **libnpf 绕开 VPN 时连不到另一块本地网卡上的对端**（2026-12-14，`tools/orb-e2e.sh` 发现）：VPN 占着默认路由时，libnpf 内置的钩子（`vpnbypass.c`）把它的 UDP 套接字绑到物理网卡（macOS 的 `IP_BOUND_IF`）。这样到虚拟机网桥（OrbStack、Parallels）或别的本地网卡上的对端的包出不去，直连一直“没有回应”。现在只有测试用的开关 `YCODE_NPF_NO_BYPASS=1`（窗口和主机两边：`npf_udp_hook_set` 换成什么都不做的钩子，跟着路由表走）。该在 libnpf 里修：目的地址在某块非隧道网卡的直连网段里时不绑；或者 ycode 自己的钩子按对端地址决定。 原因（2026-12-23）：钩子建套接字时不知道目的地址，只能按默认路由选网卡（`vpnbypass.c` 的 `npf_vpn_bypass`），所以要改接口才能按对端决定。

- **agent 还没起来时“发出就停”有时停不住**（2026-12-16，没查）：自测 STOPEARLY（同一帧里发一条消息再 `CMD_CANCEL`）在这次运行里还没起过 agent 会话时，5 次里 3 次 agent 仍然回答了（`answered=4 status=2`），agent 已经在跑时 3 次都停住了。可能是停止在 agent 启动期间丢了，也可能是重开会话时把上一次停掉的那条又答了。发现于让自测跳过基础那一轮对话的时候；STOPEARLY 现在带 `YCODE_SELFTEST_TURN=1`，照原样在 agent 跑着时测，冷启动的情况待查。 **可能的原因**（2026-12-23 读代码得出，没有复测）：会话条目没载入时消息被推迟，停止却立即执行，见 `docs/design/stability/scan-1223.md` 的 SC2，第 20 批第 1 步修。

**悬空指针和地址复用排查（2026-12-03）之后还剩的**（排查到的都修了，见 git 记录；下面是修法留下的边界）
- 客户端编号按环轮着给（`core/clients.c`），刚断开的那个编号要等其余 15 个都用过才再给出去；结果里只带编号、不带代次，所以理论上仍可能发错，只是要在一个任务的时限（最多 120 s）内连上断开 16 次。
- Windows 上用量统计的“本地日”取自 CRT 的时区：用户从设了 IANA 名 `TZ`（如 `Asia/Shanghai`）的 shell 启动 ycode 时，MSVC 的 CRT 会把它当成 UTC，统计按 UTC 切分日期。不设 `TZ`（GUI 启动的常态）时是对的（2026-12-10 实测）。
- `os/pty_win.c`：读写线程超时不结束时，这个终端的状态（`yb_pty`、它的锁和句柄）故意不释放，记一行日志（Windows 没跑过）。

- 远程终端在用旧了的窗口数据目录里打不开（2026-12-15，没查完）：ycc.yai.best 的测试里，一个跑过二十多次切换、配对的窗口数据目录（只删过它的 `remote/`）切到远程环境后，文件、上传都正常，终端却从不发 `CMD_TERM_OPEN`（主机上的跟踪证实没收到）；新的数据目录同一台主机、同样的网络一切正常。还没找到是哪份留下的状态（`state.sqlite` 里的窗口状态最可疑）。

## 剩余缺口

| 剩余缺口 | 计划 |
|---|---|
| GLFW 的输入法仍在输入法自己的窗口里组字 | GLFW 没有相应 API，不做 |
| 希伯来文、阿拉伯文、泰文、天城文等需要整形的文字显示不对 | 字形都有了，缺的是 CUI 的整形（bidi、组合符号定位）；`CUI_TEXT_SHAPING` 是实验性的，还没在 ycode 里打开 |
| PDF、Office 无法预览 | 用“用系统应用打开”兜底 |
| OpenCode 2 的套餐额度没有查（第 13 批第 5 步） | 本机没装，回答的形状核不了；装上以后照 agy / omp 的做法加进 `qcli.c` |
| Windows 只在 102windev 一台机器上跑过（2026-12-11 全量 350 通过 / 0 失败 / 13 跳过，见 `docs/testing.md`；那台的屏幕是 1024×768，要大窗口的检查在那里跳过）；Linux 只在 arm64 的 Xvfb 里跑过第一个自测场景，另外能在 Docker（AlmaLinux 8）里构建、跑单元测试并打出 x64 和 arm64 的包 | Windows 的偶发项待查；npm 的 `.cmd` 垫片已能解析后直接启动（L4，`base/cmdshim.c`，见 `docs/platform.md`） |

## 桌面常驻（第 11 批，2026-12-04）

- Linux 的托盘（StatusNotifierItem，计划第 8 步）没做：要自己实现 D-Bus 协议的客户端（没有许可证合适的可以 vendored 的库，libdbus 是 AFL/GPL、sd-bus 是 LGPL），这里也没有 Linux 机器能验证。现在 Linux 上 `yc_tray_available` 为假：窗口默认用进程内 core，关窗口即全部退出；`ycode --core` 是纯 core。
- macOS 上托盘的系统通知只在 app 包里有（`notify_mac.m` 的要求）；开发构建窗口异常退出时只有菜单行和警告图标。
- “窗口无响应”的判定（事件等了 30 s 没取走）在原生模态框（文件选择框）开着很久时可能误报；没实测过。
- Windows 的常驻进程（托盘在 core 进程里）只做了交叉语法检查，没在 102windev 上跑过。

