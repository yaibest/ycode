# 网络层：实现

设计在 [`design/os/network.md`](design/os/network.md)（N1–N12，2026-12-11 定）。这里写做成了什么样、和设计不同的地方、实测。

## 分层

| 文件 | 做什么 |
|---|---|
| `third_party/ybase/src/base/url.c` | 拆 URL（只认 http / https / ws / wss，带 `user@` 的拒绝）、本机和私有地址的判断（IPv4、IPv6、映射地址；`010.0.0.1` 这种前导 0 拒绝）、重定向的 `Location` 按原 URL 解析、`NO_PROXY` 匹配。纯函数，`fuzz_url` |
| `third_party/ybase/src/base/httphead.c` | 响应头：找到头的结尾、状态码（`HTTP/2 200` 也认）、按名字取值。64 KB 上限。纯函数，`fuzz_httphead`。放在 base 是因为 os 层的 curl 实现要用 |
| `third_party/ybase/src/os/http.h` | 三种实现的共同接口和“必须一致的行为” |
| `third_party/ybase/src/os/http_curl.c` | curl 子进程，libuv 读 stdout（Linux 用；三个平台都编进来，`YCODE_HTTP=curl` 切过去） |
| `third_party/ybase/src/os/http_mac.m` | NSURLSession（ARC） |
| `third_party/ybase/src/os/http_win.c` | WinHTTP，异步模式 |
| `third_party/ybase/src/os/net.c` | 宿主：放行规则、队列、截止时间、重定向、上限、代理、日志、指标，以及给线程池用的阻塞桥 `yb_net_fetch` |
| `third_party/ybase/src/text/sse.c` | SSE 解析，纯函数，`fuzz_sse` |
| `third_party/ybase/src/os/wss*.h`、`wss_mac.m`、`wss_win.c`、`third_party/ybase/src/os/ws.c` | WebSocket，见下面“WebSocket” |

`tools/check-deps.sh` 禁止 `src/ui/` include `os/http.h` 和 `os/wss.h`（N1：只有 core 上网）。

## 接口怎么用

- **新代码**用 `yb_net_start`：在 loop 上调，回调也都在 loop 上；`collect` 收整个体，`to_file` 写文件（IO 车道，0600，失败时删掉），否则 `on_data` 流式给。`on_done` 恰好一次；`yb_net_cancel` 之后一句话都不再说（连 `on_done` 也没有）。拒绝（URL 不合规、队列满）也走 `on_done`，在下一轮 loop，不在调用里面。
- **请求体来自文件**：`from_file`（2026-12-25，ybase 0.7.0），由实现边读边发，不整个进内存；和 `body` 二选一。NSURLSession 用 `uploadTaskWithRequest:fromFile:`，WinHTTP 每次 64 KB，curl 用 `upload-file`（URL 以 `/` 结尾时它会把文件名接上去，那时改用 `data-binary @文件`，会进 curl 的内存）。文件不在就是 `YB_NET_PROTOCOL`；macOS 上要自己先查，系统对不存在的文件会发一个空的体还说成功。multipart 的头尾由调用方写进这个文件（bot 的渠道这样发文件）。
- **线程池上的老代码**用 `yb_net_fetch`：同样的请求，阻塞到结束。它占着这个池线程，和原来的 curl 一样；任务的取消标志（`proc.h` 的运行限制）置上或者过了截止时间就放弃，loop 那边把请求取消掉。新代码不用它。
- 错误类别（N7）加了两个：`YB_NET_BUSY`（队列满）、`YB_NET_FILE`（写不进文件）。`yb_net_why_id` 给每类一个 `core-net-*` 的消息 id；`yb_net_reply_why` 优先给外面的原话（curl 的 stderr、系统的错误文字），没有才给 id。

## 和设计不同的地方

- **curl 不写任何文件**：设计里 URL、头、key 放临时配置文件，请求体走 stdin。实际是整份配置（包括请求体，`data-raw`，不会把 `@` 当文件名）都从 stdin 交给 `curl -K -`，key 既不进命令行，也不落盘。启动时仍清理旧版本留下的 `curl-*.cfg`（`providers.c`）。
- **curl 不加 `--compressed`**：Windows 自带的 curl 没有 zlib，这个选项会让它直接失败。curl 不发 `Accept-Encoding`，服务器就回原样。NSURLSession 和 WinHTTP 照常解压。
- **curl 只用 7.54 就有的选项**（Windows 10 1803 带的是 7.55），所以不检测版本；遇到不认识的选项（退出码 2、4）报 `UNAVAILABLE`。
- **响应头解析放在 base**（设计写的是 `third_party/ybase/src/os/head.c`）：os 层只能 include base。
- **NSURLSession 不限制头的大小**，所以 64 KB 的头上限在 `core/net` 再查一次。
- **WinHTTP 的三处**（102windev 实测出来的）：
  1. 一次读满 64 KB 的 `WinHttpReadData` 会等缓冲区满才返回，流式事件全挤到最后。改成先 `WinHttpQueryDataAvailable`，有多少读多少。
  2. 连接中途断开、体不够 `Content-Length` 时，WinHTTP 当成正常结束。所以没压缩的响应按 `Content-Length` 数字节，不够就报 `CONNECT`。
  3. 代理拒绝 CONNECT（403）时，WinHTTP 把代理的 403 当成服务器的响应交上来。https 请求的响应头到了却没有服务器证书（`WINHTTP_OPTION_SERVER_CERT_CONTEXT`）时，说明这个回答是代理自己给的，报 `PROXY`。
  4. `WinHttpCloseHandle` 可能在调用里面就回调 `HANDLE_CLOSING`，所以关句柄都放到系统线程池上做，保证 start、cancel、release 里面不会有回调。
- **代理认证**：WinHTTP 收到 407 时，用当前登录的 Windows 身份（Negotiate 优先，其次 NTLM）重发一次；macOS 由 NSURLSession 按系统处理；curl 不做。
- **局域网 http**（N5）：IP 直接写的按地址判断；主机名先用 `uv_getaddrinfo` 解析，所有地址都是私有的才放行。设计里的 `*.local` 规则不单独写，`.local` 名字解析出来的地址照样判断。`Info.plist` 加了 `NSAllowsLocalNetworking`。
- **测试用的映射**：`YCODE_NET_TEST_MAP="https://example.test=http://[::1]:5000"` 把以前半段开头的 URL 换成后半段，几条之间用逗号（`wss://…=ws://…` 也行），只在 `YCODE_SELFTEST` 设了时认。取代了原来的 `YCODE_CURL_CMD` 和 `tests/fake_curl.sh`。
- **测试用的证书**：`YCODE_HTTP_CACERT` 只有 curl 实现认（`cacert`）；`tools/test-update.sh` 用 `YCODE_HTTP=curl` 加它，取代 `YCODE_UPDATE_CACERT`。

## 迁过来的七处（N10）

| 哪里 | 现在 |
|---|---|
| `providers.c` 拉模型列表 | `yc_api_get`（`yb_net_fetch` 上的薄层：默认带 `Authorization: Bearer`、`x-api-key`、`anthropic-version`，或者调用方自己的头，都标成 secret） |
| `quota.c` | `yc_api_req` |
| `modelmeta_state.c` | `yc_api_get` |
| `login.c` 本机回调 | `yc_api_get` |
| `update.c` 检查 | `yb_net_fetch`，只认 https 开头的地址 |
| `update.c` 下载 | `yb_net_fetch` 的 `to_file`，64 MB，暂时性错误重试 3 次 |
| `files.c` `RK_NETIMAGE` | `yb_net_fetch`，10 MB、30 s |
| `mcptest.c` | `yb_net_fetch`，服务器的头只在内存里；允许局域网 http（用户自己配的服务器） |

`yc_curl_get` / `yc_curl_req` 删了。**这七处仍是线程池上的阻塞任务**（NET 车道，经 `yb_net_fetch`），等网络时占着线程，和以前一样；改成 `yb_net_start` 的异步写法留到以后逐个做。新的流式用法（文本任务直连 API、bot 的长轮询）一开始就用 `yb_net_start`。

## 上限和计数

都是 `net.h` 里的常量：同时 32 个、同一主机 6 个、排队 256 个（再多报 BUSY）、每个请求在途 256 KB（超过就暂停那个实现，降到一半再继续）、内存里收的体最多 64 MB、重定向 3 次、连接 15 s。SSE 一个事件 1 MB。`RK_STATS` 多一行 `net`：开始数、进行中、排队、排队峰值、重定向、暂停次数、收到的字节、成功、超时、取消。

失败的请求在 stderr 写一行（`YCODE_TRACE_NET=1` 时每个都写）：方法、主机、不带查询串的路径、状态、类别、毫秒、字节、实现名。请求头从来不写。

## 测试

- 单元测试 `test_net`（`YCODE_UNIT_ONLY=net build/ycode_unit` 只跑它）：纯函数部分，然后同一组用例对这个平台的每种实现各跑一遍（macOS：curl 和 NSURLSession；Windows：curl 和 WinHTTP；Linux：curl），对着 `tests/mock_net.py`。用例有：GET、带体的 POST、流式 SSE（检查事件是陆续到的）、4xx 带体、重定向（跟随、跨主机时 secret 头留下、死循环、不跟）、内存上限、写文件（3 MB，过了信用会暂停再继续）、文件超限时删掉、空闲超时、总超时、中途断开、gzip、超大的头、http 到公网被拒、头里的换行被拒、带用户名的 URL 被拒、连接被拒、DNS（见下）、自签证书被拒、代理拒绝 CONNECT（并检查代理确实被问到了）、流式中途取消（之后没有回调，下一个请求照常），以及线程池的桥（成功、超时后放弃）。
- 2026-12-11 实测：macOS 两种实现、102windev 两种实现，各 87 项全过（Windows 上 DNS 那项也跑了）。
- 2026-12-25 加了从文件上传（大小和 SHA-256 对得上、文件不在）：macOS 两种、102windev 两种都过。
- **这台 Mac 上的两个坑**：
  - DNS 对任何名字都给地址（假 IP 的代理），`no-such-host.invalid` 也能解析，DNS 那项就跳过并说明。
  - **第一个请求一开始就超时**（2026-12-29；macOS CI 的运行 52469336711、51714729537，都是 curl 的第一个 GET /echo，写着 `timeout 35823ms`，可截止时间是 10 s）：不是 curl 慢。等 `mock_net.py` 起来那段 loop 没有转，它缓存的时间还是之前的，截止时间从那时算起，loop 一转就过了。那两次等了 36 s，平时整个 net 一组才 20 多秒；为什么那么慢没查到，超过 5 s 现在会写出来。`start_mock` 等完后 `uv_update_time`。复现：`YCODE_TEST_PYTHON` 指一个先睡 12 s 再 exec python3 的脚本，改之前必败。
  - 127.0.0.1 的临时端口会被用光：别的程序（OrbStack 的 59000 端口）不停地开关连接，留下一万五千多个 TIME_WAIT，连 127.0.0.1 时报 `Can't assign requested address`。所以 `mock_net.py` 优先监听 `::1`（IPv6 的端口是另一份）。用 127.0.0.1 的自测（`mock_api.py`）碰上这种时候也会偶发失败，重跑就过。
- `tests/mock_net.py`：上面那些用例的服务端，外加一个只会拒绝 CONNECT 的代理和一个自签证书的 https（需要 openssl）。自测 NETIMAGE 用它的 `*.png`。
- fuzz：`fuzz_url`、`fuzz_httphead`、`fuzz_sse`，各跑 60 s 无崩溃（12-11）。

## WebSocket（N9，2026-12-11）

| 文件 | 做什么 |
|---|---|
| `third_party/ybase/src/os/wss.h` | 接口和“必须一致的行为”：自动回 pong、分片拼成整条、单条超限关闭（1009）、发送队列 `YB_WSS_QUEUE` 1 MB、握手不跟重定向、证书不过就失败 |
| `third_party/ybase/src/os/wss_mac.m` | `NSURLSessionWebSocketTask`；会话配置和 `http_mac.m` 共用（`os/http_mac.h` 的 `yb_mac_session_config`、`yb_mac_net_class`）。连接的状态是一个 ObjC 对象，挂起的收发 block 持有它，主人放手后也不会碰到已释放的内存 |
| `third_party/ybase/src/os/wss_win.c` | WinHTTP：握手照 `http_win.c`（代理、证书、407 用当前身份），然后 `WinHttpWebSocketCompleteUpgrade`；一次只能有一个发送在途（WinHTTP 的规矩），其余在我们的队列里；关闭用 `WinHttpWebSocketShutdown`，对方的关闭帧在一直挂着的接收里到 |
| Linux | 还没有（`yb_wss_native()` 为 NULL，`yb_ws_available()` 为假，打开直接报 `UNAVAILABLE`）；做 Linux 实机时用 libwebsockets 加 Mbed TLS |
| `third_party/ybase/src/os/ws.c` | 宿主：`yb_ws_open` / `send` / `close` / `cancel` / `cancel_owner`。放行规则（wss；ws 只到本机，或允许时到私有地址的 IP，名字不行）、N6 的代理、同时 16 条、连接 30 s、可选的静默截止、单条 1 MB（最多可设 16 MB）、每条连接排给 loop 的消息最多 8 MB（再多关闭，TOO_LARGE）、我们的关闭 5 s 没有回应就断开、失败的一行日志、`RK_STATS` 的 `ws` 行 |

和设计不同、实测出来的：

- **NSURLSession 遇到代理拒绝隧道**，报的是“连接断了”（-1005），不是代理的错误。指定了代理且还没握手成功时，这种情况改报 `PROXY`。系统代理那条路认不出来，仍报 `CONNECT`。
- **NSURLSession 收到超长的消息**，接收的错误是 POSIX 的 `EMSGSIZE`，任务本身只说“取消了”。所以在接收那里就报 `TOO_LARGE` 并发 1009。
- **WinHTTP 的握手不是 101 时**，没有服务器证书就是代理自己的回答（`PROXY`），否则是 `PROTOCOL`，并带上状态码。
- ws 的局域网只认 IP 写法，不像 HTTP 那样先解析名字（bot 的渠道都是公网 wss，用不上）。

测试（`test_net` 的 WebSocket 部分，对着 `mock_net.py` 的 `/ws`）：回声（文本、二进制、带 NUL）、握手头（`X-Key` 带过去）、服务端分片、服务端 ping（检查收到 pong）、200 KB 的消息、发送队列满了被拒、不是 UTF-8 的文本被拒、服务端关闭（4000 "bye"）和之后没有回调、我们关闭（1000）、超长消息、连接被切断、静默超时、取消后没有回调、ws 到公网被拒、没人监听、自签证书、代理拒绝隧道。12-11：macOS（NSURLSession）和 102windev（WinHTTP）都全过；单元测试 net 一组 macOS 108 项、Windows 110 项。

## 还没做

- Linux 的 WebSocket（见上）。
- 上面七处改成异步。
- 设置里的代理（`network.proxy`）core 已经读，界面上还没有这一项。
- 第 0 步列的“没验证的”里，ATS 对不在 `.app` 里的开发构建管不管、PAC 下的实际行为，没有专门验证；单元测试在开发构建里连 `http://[::1]` 是通的。
