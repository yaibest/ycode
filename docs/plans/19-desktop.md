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
- D7：做完（12-23，连同“桌面节点归账号”）：平台的 `claim_new` 和节点记录的 `kind`、`of`（`../ycode-platform` feeabf4，2026-12-23 用户同意后部署到 ycc.yai.best：镜像 `0.1.5-desk-feeabf4`，旧容器停着留作回滚）；libyremote 的 `node`、`claim` 消息；ycode 的认领、分享码、掉线后自己重新要凭据；`tests/desk-account-check.sh` 在本机平台上全过；部署后 `tests/desk-platform-check.sh`（P2P、`RELAYS=1`）过，线上的 `claim_new` 有应答。没做：在 ycc.yai.best 上用真实账号走一遍归账号（那里关了密码注册，只能 GitHub 登录）。

## 要用户定的（做的过程中收集，做完一起问）

用户的回答（2026-12-22）：

1、2. 桌面节点归不归账号、平台上用配对密码还是分享码：**归账号**（12-23：“套餐还是有必要的，挂在自己的节点上的”）；归了账号就用一次性分享码，配对密码只在没归上时用。做法见 `docs/remote.md`。
3. “正被查看”放在状态栏和托盘：**可以**。
4. 收到的文件：**以后 ycode 的远程会做文件传输**，到时一起定；现在照旧落“下载”。
5. 凭据不绑定公钥：**做了安全分析**（下面），结论是现在可以接受；撤销设备时也换桌面的直连密钥：**做了**（12-23，见 `docs/remote.md`）。
6. 测试平台上的测试设备：**清了**（171694613、413118722 从 ycc.yai.best 的 state.json 删掉，删之前备份在服务器的 `/root/ycp-deploy/cleanup-20261222-230002/`）。`tests/desk-platform-check.sh` 以后每跑一次还会多两台（主机和桌面节点，末尾打印号码），平台没有删设备的接口，要手动清。

### 1 的解释（问的时候写的，12-23 之前的情况）

平台上的每台设备（libnpf 节点）有一个编号，可以属于某个账号。属于账号的设备：出现在那个账号的设备列表里、可以开分享码、走中转时按那个账号的套餐计费限速。ycode 的远程主机是你用认领码认领进账号的。桌面节点是另一个节点（型号 yremote），没人认领它，所以不属于任何账号，于是：

- 好处：不出现在任何人的设备列表里（原来的 D7 就不需要了）；平台不用改。
- 代价：开不了分享码（平台默认要求设备有主人），所以用配对密码代替；走中转时不计到你的套餐、也不受套餐限速；如果某个平台开了 `--relay-needs-owner`（只给有主人的设备中转），桌面就只能 P2P，打不通时连不上。

要归账号：平台加一个接口，让已登录的远程主机替同一台机器的桌面节点要认领码；之后可以改回一次性分享码、按 yremote 型号计费，但它会出现在设备列表里，又要做 D7（标记后不列出）。

