# 第 19 批：远程桌面

[计划总览](README.md) · 设计：[远程桌面](../design/remote/desktop.md) · 会动的仓库：ycode、`yaibest/libyremote`、YRemote（`../yremote`）、平台（最后一步）

**状态**：2026-12-22 立项并开工（用户：按这个计划一直做到远程桌面完整接进 ycode，要用户定的事收齐了最后一起问）。

## 步骤和闸门

| 步 | 仓库 | 内容 | 闸门 |
|---|---|---|---|
| D0 | 两边 | YRemote 的 CUI、YKit 跟上 ycode（`cb7e631`）；本文和设计 | YRemote `tests/run.sh` 全过 ✔ |
| D1 | libyremote | 凭据认证：一次性、60 s、绑定公钥、权限上限；“只认凭据”的开关；凭据管道的消息格式（纯头 + 编解码）；节点身份目录由程序给 | 库的单测：过期、用两次、换钥、越权、只认凭据时同账号 owner 被拒；新解析器有 fuzz target，跑 60 s |
| D2 | ycode | submodule `third_party/libyremote`；CMake（zstd 用 ycode 的）；`check-deps.sh` 的分层规则；`tools/fuzz.sh` 带上库的 target；`THIRD-PARTY-LICENSES.txt`；`NOTICE` | macOS 构建、`ycode_unit` 通过；`check-cross.sh` 通过；`ycoded` 不链接 libyremote |
| D3 | ycode | `ycode --desk-agent`（`src/desk/`）；core 拉起和看着（`core/remote/desk.c`）；`PREF_DESK_ALLOW`；`EV_HELLO` s1 的 `desk`；`CMD_DESK_OPEN` / `EV_DESK` / `RK_DESK` / `CMD_DESK_KICK` 登记 `route.c`；凭据管道；型号凭据和认领 | 单测：VIEW 档只拿到看的权限、开关关着被拒、远程客户端改不了开关、凭据不进日志；`ycode_wireclient` 要到凭据；desk-agent 空闲的内存和 CPU 量过 |
| D4a | libyremote + YRemote | 从 YRemote 的 `window.c` / `main.c` 搬出 `yr_desk`（连接组、控制页、侧栏行、横幅）和 `yr_desk_host`、功能位；YRemote 改用它 | YRemote `tests/run.sh` 全过；截图和搬之前一致；回环延迟 p50 差不到 1 ms |
| D4b | ycode | 侧栏区、主内容区切页、`src/ui/desk/` 的宿主实现、`client/desk.c`、key hook 和切回组合键、`YC_ROOT_HOME` 终端、快捷键和命令面板、自测 DESK | 自测 DESK：本机回环（另一个数据目录当主机）看到画面、切页、切回、切环境、终端 `pwd` 是主目录；三种布局和 `1100x600` 的截图 |
| D5 | ycode | 被控端：横幅、托盘标记、设置页那一组；G9 的权限请求；真实网络 | Mac ↔ 102windev 两个方向；P2P、只走中转、限速中转各一次；看、控、剪贴板、文件、声音 |
| D6 | ycode | Windows 服务模式 `--desk-service` | 102windev 装、卸各一次；锁屏、UAC 能点；和 YRemote 的服务共存 |
| D7 | 平台 | 设备记录的 `kind`，YRemote 的设备列表默认不列桌面节点 | 用户同意后部署（备份、旧容器留着） |

```
D0 ──► D1 ──► D2 ──► D3 ──► D4b ──► D5 ──► D6
              D1 ──► D4a ──┘                 D7（D5 之后）
```

## 进度

- D0：做完（12-22）：YRemote 的 CUI、YKit 跟上；设计和本计划。
- D1：做完：libyremote `proto/grant.h`（一次性凭据）、`host` 的 `grant_only`、`viewer` 的 `grant`；YRemote 的 `tools/lab/grant-check.sh`。
- D2：做完：submodule、CMake、`check-deps.sh` 的分层、`fuzz.sh`、许可证。
- D3：做完：`ycode --desk-agent`（libyremote 的 `service/granted.h`）、`core/remote/desk.c`、直连和平台两条路（平台上是桌面节点的配对密码，见“要用户定的”1、2）；`tests/desk-check.sh`、`tests/desk-platform-check.sh`（测试平台实测）。
- D4a：做完：控制页进库（`yr_desk`），YRemote 改用它，11 张控制页截图逐字节一致。
- D4b：做完：侧栏的区、控制页盖在主内容上（A、C、工作台；`shot-diff.sh` 33 张不变）、凭据交接、主目录终端、⌘⇧D；`tests/desk-ui-check.sh`。
- D5：做完：设置页的一组、状态栏和托盘的“正被查看”、desk agent 只在远程开着时跑；`tests/desk-host-check.sh`；Mac ↔ 102windev 真实两台机器（直连局域网）。经平台：P2P 和只走中转（UDP 中转）都在一台 Mac 上测过；没做：限速的中转、跨城的真实网络。
- D6：做完：Windows 的服务模式（`ycode --service`、`--agent`、安装卸载），102windev 上装、看锁屏、卸载。
- D7：**不需要了**（见“要用户定的”1）：桌面节点不属于任何账号，本来就不在任何人的设备列表里。

## 要用户定的（做的过程中收集，做完一起问）

1. 桌面节点归不归主人的账号：现在不归（平台不用改）。要按 yremote 型号计费限速，平台得加“已登录的主机替同一台机器的桌面节点要认领码”的接口。
2. 平台上用配对密码（每次换、没人看后作废并删配对）而不是一次性分享码：分享码要节点有主人；1 选了归账号就可以改回分享码。
3. “正被查看”放在状态栏和托盘，不是窗口顶上的横幅（ycode 的横幅不能点，顶上加一条要动整个布局）。
4. 收到的文件落这台电脑的“下载”，不是项目根（项目在那台机器上）。
5. 凭据不绑定查看端的公钥（查看端的节点在打开时才建，事先不知道公钥）；凭据只经环境自己的加密连接交给这个窗口，一次性、60 s。要不要做“先建节点、再要凭据”的两步打开？
6. 测试平台上每跑一次 `tests/desk-platform-check.sh` 多一台不属于任何账号的测试设备（这次是 171694613）：要不要清？
