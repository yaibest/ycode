# 第 16 批：NAT 探测和打洞

[计划总览](README.md) · 设计：[平台](../design/remote/platform.md)“NAT 探测和打洞”（PN1–PN7）；协议：`third_party/libnpf/docs/design/nat-traversal.md`、`third_party/libnpf/docs/protocol/signaling.md`“呼叫与端到端连接”

**状态**：2026-12-16 立项，排在所有批次之前（用户定：用 libnpf 就是为了打洞）；第 1–5 步 12-18 做完，随平台 `v0.1.3` 发布和部署。只剩一道闸门：正式平台上跑一天，把直连比例和时间写进 `docs/remote.md`。代码在平台仓库（`../ycode-platform`，Go）；ycode 这边只在需要时改 libnpf 的补丁和远程的界面。第二个公网 IP 的机器用户会给（E3 和测试用）。

## 目标

- 经平台的会话能直连（P2P）就直连，打不通才走中转；状态栏显示 P2P。
- 节点有真实的 NAT 画像（`udp=1`、映射方式、端口分配、过滤），换到 WS 中转的会话在 UDP 恢复后自己回到 UDP。
- 直连的比例和从呼叫到直连的时间量得出来（[第 9 批](09-remote.md)第 4 步的完成标准）。

## 现状（2026-12-16）

- libnpf 这一边齐了：探测、S0–S4 和 S2B 的执行、提名、交给 AnLiu、失效时退回中转。
- 平台没有探测（`welcome` 没有 `ticket`、`probe_keys`、`probe`），节点都是 `udp=0`；呼叫转给对方的候选是空的（`calls.go` 的 `"cand": []`），没有 `punch_start`；中转和 SIV 的封装（`internal/npf/siv.go`，有 `LabelProbe`）、跨语言的向量（`vectors_test.go` 生成 libnpf 的 `vectors_go.h`）已经有。
- 平台只有一台服务器、一个公网 IP（`38.22.92.78`），没有中转节点。

## 步骤和闸门

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 设计 | 前置 | 闸门（全部满足才开下一步） |
|---|---|---|---|---|
| 1 | **探测**：`probe_master` / `ticket_secret`；`welcome` 的 `ticket`、`probe_keys`、`probe`，每天的 `keys`；E1（和中转共用 3478，按报文分流）、E2（3479）应答 `BIND_REQ` / `BOUNCE_REQ`，限流、地址证明；`nat_report` 存下、`pub_proof` 验证。顺带：`--behind-proxy` 时信任本机网卡的地址（反向代理在本机、用公网 IP 连上来时 `X-Forwarded-For` 被丢掉的问题） | PN1、PN3、PN4 的前半 | 无 | Go 单元测试：探测报文对 libnpf 的向量（`vectors_test.go` 加探测封装、票据、证明的向量，C 侧 `vectors_go.h` 跟着生成）；分流：中转报文和探测报文混着发，两边都不误收；e2e（改用 ycode vendored 的 libnpf，带补丁）：节点登录后 `udp=1`、画像不再是全 UNKNOWN；会话被推到 WS 后 `udp_again`（测试里调短）内回到 UDP；部署到测试平台后 Mac 和 Windows 的日志里有画像 |
| 2 | **E3**：中转节点应答探测（同一份代码），平台经控制通道发当天和次日的 `probe_key`（不发秘密）；按编号给每个节点分一个公网 IP 不同的在线节点当 E3，上下线推 `probe` | PN2 | 1 | 单元测试：E3 的分配、上下线的 `probe` 推送（30 秒内打散）；节点验不出票据时照样应答、不出证明；在用户给的第二台机器上装一个中转节点后，真实设备测出 EIM / ADM / APDM（不再是 UNKNOWN） |
| 3 | **S1、S0 和调度**：候选（`call` / `incoming` 应答里的，加中转看到的 R）按呼叫过滤后转给对方；`punch_start`（S1 收到即开始、`lead` 时带 `start_at`）、`punch_result`、`punch_request`、`punch_update`、`punch_info{cand}`；调度的纯函数和事件表；同一公网 IP 时先试 `host4` | PN4 的后半、PN5 | 1（E3 没有时也能做，只是给得出 S1 的少） | 调度：表驱动的单元测试覆盖第 9 节每一行；策略：7.1 决策表每一格一个用例；e2e：两个本机节点打通 S1，路径是 P2P，中转在 30 秒后释放；OrbStack 虚拟机里两个网络命名空间各在一个 EIM 的地址转换后面，打通 S1；真实的 Mac ↔ Windows（两边都是家用网络）至少一次直连 |
| 4 | **难侧**：S2（每轮现测）、S3、S4、S2B 的计划和 `start_at` 同步、`punch_info{port}` 转发；`seen` 学到的端口段；`busy` / `pressure`，主叫难侧同时一个、间隔 15 秒；`skip: no_strategy` | PN5、PN6 的前半 | 3 | NAT 实验环境（虚拟机里的命名空间：随机端口用 `--random-fully`，顺序分配和端口块用一个小的用户态 NAT 模拟器，第 4 步里写）：每种组合按 7.1 给出的策略打通或给 `no_strategy`；每侧开的 socket 和喷的包不超过第 8 节的上限（计数断言） |
| 5 | **收尾**：呼叫记录和控制台（画像、每一轮、直连比例和时间）；暴力打洞的开关；部署（3479/udp：防火墙、docker、安装向导、`docs/deploy*.md`）；用户给的机器上装中转节点；实测直连比例和时间，写进 `docs/remote.md` | PN6 的后半、PN7 | 2、3 | 正式平台上 Mac ↔ Windows、Mac ↔ 服务器跑一天：直连比例和 P50 / P95 时间写进文档；平台仓库的 e2e 全部通过；ycode 这边远程相关的自测通过 |

```
1 ──► 2 ──► 5
1 ──► 3 ──► 4 ──► 5
```

第 2、3 步可以并行：E3 只影响画像的准确，不影响调度和 S1 的代码。

## 开工时先验证的

- **E1 能不能和中转共用端口**（第 1 步）：中转的 UDP 读循环先认中转报文，剩下的再按探测解密；混发时有没有中转报文被当成探测、探测被当成中转。分不开就 E1 单独开端口（多一个要放行的端口）。
- **e2e 用哪份 libnpf**：平台的 `e2e/run.sh` 默认用 `sources/libnpf`（上游，不带 ycode 的补丁）；改成 ycode vendored 的 `third_party/libnpf`，和真实客户端一致。
- **libnpf 对 `probe` 只有两个端点时的行为**（E3 没有时）：画像、打洞的降级和文档一致（UNKNOWN 按难侧）。

## 不做的

- UDP 信令（`SIG_HELLO` 那一套）、多台信令服务器：和打洞无关，以后。
- 低 TTL 预热（7.9，默认关）。
- UPnP / PCP 端口映射：libnpf 自己做，平台不管。

## 进度

- 2026-12-16：立项。前置的修复已经提交：libnpf patch 0003 的“对方静默”从数据开始在途时算起（ycode `4a37d52`），否则空闲后的第一个请求会把好好的 UDP 中转判成丢数据。
- 2026-12-17：第 1 步的代码做完（平台仓库，未部署）：E1 和中转共用 3478（中转先认：只有在某个分配的密钥下认证通过的才算中转的，其余长度合适的再按探测解，混发的测试 `TestProbeRelayDemux`），E2 在 3479；`welcome` 和每天的 `keys`（`keys` 也带 `probe`：libnpf 从它重读端点）；`nat_report` 和 `pub_proof`；`--behind-proxy` 信任本机网卡的地址。e2e 改用 vendored 的 libnpf：libnpf 的 C 代码封出的 `BIND_REQ` / `BOUNCE_REQ` 与 Go 逐字节相同、Go 的 `BIND_RESP` 在 C 里能解开；节点 `nat: udp=1 … filter=ADF`；推到 WS 的会话回到 UDP。UDP 中转 119 项、WS 中转 91 项全过，`go test -race` 通过。共用 E1 时发现 libnpf 探测期间吞掉了来自探测服务器地址的所有包（包括中转的），补了 patch 0005。剩下的闸门：部署到测试平台后真实设备的画像。
- 2026-12-17：第 1 步部署到测试平台（`38.22.92.78`，镜像 `ycode-platform:0.1.2-probe-877d367`，旧容器停着留作回滚，备份在服务器的 `/root/ycp-deploy/`）：3478、3479 从外网可达，登录日志里是客户端的真实 IP（`--behind-proxy` 的修复）。真实设备的探测（同日 00:49，重启平台后抓 3479）：Windows（`39.130.111.247`）和 Mac 主机都向 E2 发 `BIND_REQ` / `BOUNCE_REQ` 并收到应答，过滤测试的第二个包发到了它们的另一个映射，应答都短于请求：第 1 步的闸门满足。
- 2026-12-17：第 3 步部署到测试平台（镜像 `ycode-platform:0.1.2-punch-5e1d19d`，上一版停着留作回滚）。没有 E3 时真实设备的映射是 UNKNOWN，呼叫都是 `deferred:<策略>`、照旧走中转。
- 2026-12-17：第 3 步的代码做完（平台仓库 `5e1d19d`，未部署）：候选按呼叫过滤后转给对方（`incoming`、`call_accepted`、`punch_start`；中转看到的 R 当 srflx，轮次中 R 来了或变了发 `punch_info{cand}`）；7.1 决策表整张做成纯函数，这一版只执行 S1（含 S0 的 IPv6、同一公网 IP 的 `host4`），S2 / S3 / S4 / S2B 记成 `deferred:<策略>` 留在中转上，`skip: no_strategy` 照发；第 9 节的调度是纯函数，每个呼叫一个计时器；`punch_result`（`early`、`busy`、`seen` 存下）、`punch_update`、`punch_request`、`punch_info{port}` 重建转发；呼叫记录有每一轮和最后的路径。单元测试：调度表每一行、决策表每一格、候选过滤；e2e 加了一段（平台用测试开关 `--test-one-host`、`--test-probe-e3` 重启，E3 是 127.0.0.1 的第三个端口，两个节点 `test_one_host`）：测出 EIM、第一轮 S1 约 25 ms 直连、30 秒后中转释放、记录里有这一轮；UDP 中转 135 项、WS 中转 91 项全过，`go test -race` 通过。OrbStack 的两层 NAT 和真实 Mac ↔ Windows 的闸门还没做。
- 2026-12-17：第 4 步的代码做完（平台仓库，未提交、未部署）：S2（每轮现测 q0、`punch_info{port}`）、S3、S4、S2B 都执行，`punch_start` 按 libnpf 执行器读的字段给每侧的数（喷包 2000 个、每秒 200 个，难侧 256 个 socket、端口块的 1/8，超时 150 ms + M / 速率 + 1.5 秒，S2B 的 W 32、4 遍，`start_at` 取两侧单向时延的较大值 + 100 ms、难侧早 100 ms），第 8 节的上限；`seen` 学到的端口段（一天、按“公网 IP | 映射 | 分配 > 对方公网 IP”）、猜的范围落空后改全范围；主叫难侧同时一个、端口紧张时间隔 15 秒（按主叫）、`busy` 时 `punch_info{stop}`；暴力打洞开关（平台和账号，API 有了，控制台的页面留到第 5 步）。单元测试、本机 e2e（另加强制 S3、S2 的两轮：UDP 中转 176 项、WS 91 项）通过；NAT 实验环境（`e2e/natlab/run.sh`，OrbStack 虚拟机里的命名空间，Linux 的 MASQUERADE / `--random-fully` 和自写的用户态 NAT `natsim`）12 个用例全过：S1、按过滤的 S1、S2、S2B、S3（随机、端口块、端口块猜错后全范围）、S4（随机、端口块）打通，随机↔随机、端口块↔随机、暴力打洞关闭时 `no_strategy`，socket、喷包和 NAT 映射数都在上限内。
- 2026-12-17：第 2 步的代码做完（平台仓库，未提交、未部署）：中转服务器用同一份 `natprobe.go` 在 UDP 中转端口上应答探测（中转模式：和 E1 一样先让分配认领，剩下长度合适的按探测解）；平台经已认证的节点控制通道只发当天和次日的 `probe_key`（连上时、每个 UTC 日的第一次 sweep），不发 `probe_master`、`ticket_secret`；中转服务器只验封装、60 秒时间窗、长度，按源 IP 限流，任何票据字节都收，`BIND_RESP` 不带证明（libnpf `natprobe.c` 只取 E1 的证明和服务器时间），`BOUNCE_REQ` 也应答。E3 = 在线、未停用、IPv4 和平台不同的中转服务器，按 id 排序后用节点号（客户端 id）取模，名字在连上时解析；集合变了时，端点变了的在线连接各在 30 秒内随机一刻收到 `probe`（每个连接最多一个计时器，到时端点没变就不发）；`--test-probe-e3` 设了时仍优先。单元测试（选择、推送的打散和上限、无票据应答、日密钥和刷新）、`go test -race`、本机 e2e（UDP 176 项、WS 91 项）通过；NAT 实验环境加了 4 个用真实 `relay` 进程当 E3 的用例（第二个 IP 上），16 个全过，测得 EIM/EIM、EIM/APDM、EIM+EIF/APDM、ADM/EIM。剩下的闸门：用户的第二台机器上装中转服务器后真实设备的画像。
- 2026-12-18：测试平台上跑的是 `0388c94`（镜像 `ycode-platform:0.1.2-e3-0388c94`，第 2、4 步；`89e5f80` 停着留作回滚）。中转服务器有两台，都在 hk，都当 E3：`acck-hkcm-1`（`122.10.114.85`，12-17 起）和 `acck-hkcm-2`（`216.176.237.250`，12-18 装，systemd 服务 `ycode-relay`，平台的 `install.sh relay`，自签证书），平台日志 `E3 from 2 relay servers`，两台都收到当天和次日的探测密钥。真实呼叫的记录（`calls.jsonl`）：同一公网 IP 的 S1+h 在 20–210 ms 直连；手机在移动网络（`39.144.145.107`）↔ 家里的电脑（`116.249.227.56`）由 S3（random）打通（59 ms、2748 ms），说明画像已经不再是 UNKNOWN。新问题：直连后中转在 30 秒后释放，过 1–4 分钟直连断了（`the direct path lost after the relays went: a new pair`、`punch: path_lost`），会话又回到中转。
- 2026-12-18：“直连后又断开”查过了，不是打洞的问题：多数是同一局域网里的 S1（中间没有 NAT，不存在映射过期），每次都是主机先发现对方静默，换到 WS 中转后对方也不回来，50–90 秒后 `connection dead`，手机过几分钟才重新登录。是手机那头走了（App 退到后台），属于第 17 批手机端的保活和回连。第 5 步的控制台做完（平台仓库，未提交、未部署）：呼叫记录加 `p2p_ms`（从接通到第一次直连）；没打洞的呼叫记下原因（`no_udp`、`ws_relay`，此前是空的）；`GET /api/admin/punch?days=1|7|30` 和控制台的“打洞”页（直连比例：占打洞的、占全部接通的；到直连的 P50 / P95，只算有 `p2p_ms` 的；直连后又断开的次数；每种策略的轮数和打通；没打洞的原因；在线连接的画像：映射、端口分配、过滤、公网 IP 已证实；暴力打洞开关）；设备页显示它的画像，呼叫列表加“路径”一列，账号页有按账号的暴力打洞开关。用测试平台的 134 条真实记录在本地看过：24 小时内打洞的 91 次中直连 67 次（74%），占接通的 54%，S1 120 轮打通 63 次（单轮 P50 24 ms），S3 14 轮打通 4 次（1.4 s）。`go test -race ./...` 通过。
- 2026-12-18：平台发了 `v0.1.3`（第 1–5 步；GitHub release 和 GHCR 镜像 `ghcr.io/yaibest/ycode-platform:0.1.3`、`ycode-relay:0.1.3`），部署到测试平台（同样的参数，`0388c94` 的容器停着留作回滚，数据和 inspect 备份在服务器的 `/root/ycp-deploy/v0.1.3/`）；`216.176.237.250` 的中转用 `install.sh --update` 更新到 0.1.3，`122.10.114.85` 还是旧版。剩下的闸门：正式平台上跑一天，把直连比例和 P50 / P95（控制台“打洞”页，`p2p_ms` 从这次部署起才有）写进 `docs/remote.md`。
- 2026-12-18：平台 `v0.1.4`（平台自己的中转像中转服务器一样管：启用、仅兜底、关闭，套餐、容量、地区；控制台的账号选择器）发布并部署到测试平台（`0.1.3` 的容器停着留作回滚，备份在 `/root/ycp-deploy/v0.1.4/`），`216.176.237.250` 的中转也更新到 0.1.4。平台自己的中转没在控制台设置过，按 `--relay-capacity` 的默认（启用，容量 1000），行为和之前一样。
