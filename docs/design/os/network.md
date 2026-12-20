# os 网络层：HTTP、流式、WebSocket（N1–N12）

[设计总览](../README.md) · 相关：[bot 渠道的传输](../bot/channel-interface.md)（WebSocket 原来的决定在那里，本文接管）、[远程的传输](../remote/transport.md)（libnpf，不归本文）、[回复翻译](../agent/translation.md)（文本任务）

**状态**：2026-12-11 定（末尾“定下来的”五条）。**同日第 1、3、4、5、6 步做完**（第 2 步在 API 客户端那份；第 6 步 WebSocket 的 macOS、Windows 做了，Linux 按原定推后）；实现、和这里不同的地方、实测在 [`docs/network.md`](../../network.md)。模型 API 的客户端（OpenAI 等协议）在它上面，另见 [`agent/api-client.md`](../agent/api-client.md)。

## 为什么要专门设计

网络是 ycode 的基础设施，但至今没有设计过，是每个功能各自用 `curl` 拼出来的。接下来至少有三样东西要压在它上面：文本任务直连模型 API（流式 SSE）、bot 渠道（长轮询、WebSocket）、以后自研 agent（一轮里多次流式请求）。地基先做对，否则这三样会各自再长出一套。

### 现状：七处出站请求，四种拼法

| 哪里 | 做什么 | 怎么做 | 时限、上限 |
|---|---|---|---|
| `core/agent/providers.c` `yc_curl_req` | 拉模型列表 | `curl -K <0600 临时配置>`，URL、头、key、请求体都在配置里，`yb_run` 等它结束 | `MODELS_BODY_MAX` |
| `core/usage/quota.c` | 查额度（GET / POST） | 同上，`yc_curl_req` | 任务 25 s，curl 每次 20 s |
| `core/agent/modelmeta_state.c` | 抓 models.dev | 同上，`yc_curl_get` | 任务 35 s |
| `core/agent/login.c` | 替浏览器完成 Codex 的 localhost 回调 | 同上 | |
| `core/update/update.c` | 检查更新、下载安装包 | 自己拼的参数；macOS `/usr/bin/curl`，其他平台按 PATH 找 `"curl"` | 检查 15 s × 2；下载 600 s |
| `core/fs/files.c` `RK_NETIMAGE` | Markdown 里的网络图片 | 自己拼的参数，经 `sh` 起，`YCODE_CURL_CMD` 可换成假的 | 10 MB、30 s |
| `core/mcp/mcptest.c` | 测试一个 MCP 服务 | 自己拼的参数，`-i` 读头，头放在 0600 文件里 | 20 s |

入站只有一处：`core/mcp/mcp.c` 加 `core/mcp/http.c`，127.0.0.1 上随机端口的 HTTP/1.1 服务（给 agent 的 MCP），解析有 `fuzz_http`。core 和窗口之间是本机套接字（`clients.c`），不算网络。远程模式用 libnpf，自带传输。

### 问题

1. **没有流式。** `yb_run` 等进程结束才返回全部输出。翻译、直连 API、长轮询都做不了。
2. **占线程。** 每个请求在 NET 车道上占一个池线程直到结束。NET 车道并发只有 3（`sched.c` 的 `CAP`），还要和 git 的 fetch / push 共用。一次 600 s 的更新下载、一次 60 s 的流式翻译、一个 50 s 的长轮询就把它占满，此时 git push 只能排队。流式和长轮询本质上是“等网络”，不该占线程。
3. **代理。** curl 只认环境变量，不读系统代理。macOS 上 core 捕获登录 shell 的环境，有时能碰上；Windows 的 GUI 程序没有这个来源。国内用户和公司网络里的用户（系统代理、PAC）连不上。
4. **证书。** Windows 上按 PATH 找到的常常是 Git for Windows、MSYS2、Anaconda 带的 OpenSSL 版 curl，不认装进系统证书库的企业根证书；系统自带的 Schannel 版 curl 默认查吊销，内网里会报 `CRYPT_E_REVOCATION_OFFLINE`。macOS 的 `/usr/bin/curl` 用 LibreSSL 和自己的 CA 文件，钥匙串里的企业根证书可能不生效（行为随系统版本变过，没有逐个核实）。
5. **curl 的版本跨度。** Windows 10 1803 自带的是 7.55，之后随系统更新升级；旧版不认的参数会让它直接退出。没人检测过版本。
6. **四种拼法，行为各不相同。** 重定向、`https` 限制、超时、错误文字、key 怎么交出去，各处不一样。错误只有“curl 退出码 N”或 HTTP 状态，没有分类，界面没法说清是代理、证书还是超时。
7. **测试从没走过真实路径。** Windows 自测里的 curl 是 `.sh` 替身，`RK_NETIMAGE` 用 `YCODE_CURL_CMD` 换成假的。系统 curl 在 Windows 上一次都没在自测里跑过。

## 目标和不做的

**目标**：core 里所有出站的 HTTP(S) 和 WebSocket 都走同一个接口，三个平台表现一致，并且：

- 能流式，能取消，有截止时间和字节上限；
- 等网络不占线程；
- 系统代理（包括 PAC）和系统证书信任开箱即用；
- key 不进命令行、不落盘、不进日志；
- 错误分类清楚；
- 测试走真实实现（对着本机的假服务），不靠替身。

**不做**：

- 窗口进程不碰网络（N1）。
- 不做“忽略证书错误”的开关，也不做自定义 CA 的设置（企业根证书装进系统，系统认，我们就认）。
- 不做 cookie、HTTP 缓存、凭据存储、HTTP/3。
- 不做通用的 HTTP 服务端：`mcp/http.c` 那个只给本机 MCP 用的解析保持原样。远程模式要的服务端到时候另说。
- libnpf 的传输不归本文。

## N1 谁能上网：只有 core

- 网络请求只在 core 里发。窗口进程不发任何请求（网络图片已经是 core 的 `RK_NETIMAGE`），`tools/check-deps.sh` 禁止 `src/ui/` include `os/http.h`、`os/wss.h`。
- 远程模式下请求从 core 所在的那台机器出去，用的是那台机器的代理和证书。对 agent、翻译、更新检查来说这正是对的。
- 这条和 R1（UI 不直接打开项目文件）是同一个理由：远程时窗口和数据不在一台机器上。

## N2 分层和文件

```
core 的功能（textjob、bot 宿主、update、quota、providers…）
        │  只认 core/net.h
third_party/ybase/src/os/            网络宿主：在 loop 上；登记、并发、排队、信用、截止时间、重定向、指标、日志脱敏
  net.c              宿主
  sse.c              SSE 解析（纯函数，fuzz_sse）
  head.c             HTTP 响应头解析（curl 实现用；纯函数，fuzz_httphead）
        │  只认 os/http.h、os/wss.h
third_party/ybase/src/os/              每个平台一份实现，回调可能来自别的线程
  http.h  wss.h      接口和“必须一致的行为”（注释写全，测试对着它）
  http_mac.m         NSURLSession
  http_win.c         WinHTTP（异步模式）
  http_curl.c        curl 子进程 + libuv 管道（Linux；其他平台编进来作诊断和差分测试用）
  wss_mac.m  wss_win.c  wss_linux.c（推后）
third_party/ybase/src/base/url.c       URL 拆解、loopback 判断（os 和 core 都要，所以沉到 base）
```

- `os/` 只做“把一个请求在这个平台上发出去、把字节交回来”。重定向、并发、日志、重试一律在 ybase 的 `os/net` 做一次，不在三份实现里各写一遍。
- 新目录 ybase 的 `os/net` 要登记进 `core_internal.h` 的文件表和 `CMakeLists.txt` 的 `YC_CORE`。`mcp/http.c` 不挪。

## N3 os 层接口（草案）

```c
/* third_party/ybase/src/os/http.h */
typedef struct { const char *name; size_t nname; const char *value; size_t nvalue; bool secret; } yb_http_header;

typedef struct {
    const char *method;                 /* "GET"、"POST"… */
    const char *url;                    /* https://…；http:// 只能是 loopback（N5） */
    const yb_http_header *headers; int nheaders;
    const void *body; size_t nbody;     /* 借用，直到 on_done */
    const char *proxy;                  /* NULL：按 N6 的规则；"" 直连；否则 "http://host:port" */
    int connect_ms;                     /* 连上为止 */
} yc_http_req;

typedef struct {
    void (*on_head)(void *u, int status, const yb_http_header *h, int nh);        /* 一次 */
    void (*on_data)(void *u, const void *p, size_t n);                             /* 0 到多次 */
    void (*on_done)(void *u, int err, int os_code, const char *why);              /* 恰好一次，之后不再有回调 */
} yc_http_cb;

yb_http *yc_http_start(const yc_http_req *r, const yc_http_cb *cb, void *u);
void     yc_http_pause(yb_http *h, bool paused);   /* 背压：暂停后不再有 on_data，直到恢复 */
void     yc_http_cancel(yb_http *h);               /* 之后只剩一次 on_done(YB_NET_CANCELLED) */
const char *yb_http_impl(void);                    /* "nsurlsession"、"winhttp"、"curl"：进指标和日志 */
```

- **回调可能在任何线程上。** 三个实现都按这个对待，ybase 的 `os/net` 统一用 `uv_async` 转回 loop，数据块转交所有权，不复制第二次。这和 bot 文档里 `os/wss` 的约定一样。
- **重定向不交给系统。** 三个实现都关掉自动跟随，3xx 原样交给 `on_head`，由 ybase 的 `os/net` 决定跟不跟（N5）。这样三个平台在“重定向时带不带 key”这件事上不可能不一致。
- **自动解压打开**（NSURLSession 默认，WinHTTP 用 `WINHTTP_OPTION_DECOMPRESSION`，curl 用 `--compressed`），交上来的是解压后的字节，上限按解压后算，防压缩炸弹。
- `secret` 的头只交给系统发出去，日志和错误文字里一律写成 `***`。

## N4 三个实现

| | macOS：`http_mac.m` | Windows：`http_win.c` | Linux：`http_curl.c` |
|---|---|---|---|
| 用什么 | NSURLSession，`ephemeralSessionConfiguration`（不存 cookie、缓存、凭据），delegate 在一个串行队列上 | WinHTTP 异步模式（`WINHTTP_FLAG_ASYNC`），回调在 WinHTTP 的线程池上 | `curl` 子进程，libuv 起进程、读 stdout 管道，不占池线程 |
| 系统代理 | 自动（包括 PAC、WPAD） | `WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY`（Windows 8.1 起，包括 PAC、WPAD） | 只有环境变量，这是 Linux 的惯例 |
| 证书 | 系统信任（钥匙串，含企业根证书） | 系统证书库（Schannel）；WinHTTP 默认不查吊销，不会遇到 curl 那个内网报错 | 发行版的 CA 包，和其他程序一致 |
| 背压 | 任务 `suspend` / `resume` | 暂停时不再调 `WinHttpReadData` | 暂停时停读管道，curl 自己会阻塞 |
| 取消 | `cancel`，等 `didCompleteWithError` 再报 `on_done` | 关句柄，等 `HANDLE_CLOSING` 再报 | 杀进程组（Job），等进程退出再报 |
| 需要处理的 | ATS（见下） | 最低系统版本、HTTP/2 开关 | 见下面的 curl 细节 |

**macOS 的 ATS**：打包后的 `YCode.app` 受 ATS 管。loopback 默认放行；局域网 http 要在 Info.plist 加 `NSAllowsLocalNetworking`（只在 N5 放开局域网时才加）；公网 http 本来就不放行。不在 `.app` 里跑的开发构建是否受 ATS 管，开工时验证。

**curl 实现的细节**（Linux 主用；macOS、Windows 上也编进来，`YCODE_HTTP=curl` 切过去，用于诊断和差分测试）：

- **找 curl**：macOS 用 `/usr/bin/curl`；Windows 用 `%SystemRoot%\System32\curl.exe`，没有才按 PATH 找，并在日志里写明；Linux 按 PATH 找。
- **核对版本**：第一次用时跑一次 `curl --version`，记下版本和功能，参数按版本取舍，太旧（低于 7.68）就报“curl 太旧”，不再给一个说不清的失败。
- **交 key**：URL、头、key 写进数据目录里 0600 的临时配置文件，`-K` 读，用完即删，启动时清残留（沿用 `providers.c` 的做法）。请求体经 stdin（`--data-binary @-`），不再写进配置，省掉配置语法的转义，也不受长度限制。
- **读响应头**：用 `-i` 把头和体一起写到 stdout，`third_party/ybase/src/os/head.c` 解析。加 `--suppress-connect-headers`，代理的 CONNECT 回应不混进来。`100 Continue` 和多段头（重定向已经关掉）由解析器处理，有 fuzz。
- **其他参数**：`-N`（不缓冲）、`--no-progress-meter`、`--proto =https,http`（http 再由 N5 限制）、`--max-redirs 0`、`--connect-timeout`。截止时间由 ybase 的 `os/net` 管，curl 自己的 `--max-time` 只作兜底。
- **错误**：退出码映射到 N7 的类别（6 DNS、7 连接、28 超时、35/60 TLS、5/56 代理……）。

**为什么不三个平台都用库**（libcurl 或自带 TLS）：理由和 bot 文档里 WebSocket 的那一段相同，证书信任和代理是自带 TLS 最难、最容易出安全问题的部分，系统接口直接认。另外 macOS 和 Windows 不新增依赖，体积几乎不变，TLS 的安全更新跟着系统走。

## N5 统一的行为（写进 `os/http.h` 和 `core/net.h` 的注释，测试逐条对着）

| 规则 | 内容 |
|---|---|
| 协议 | 只有 `https`；`http` 默认只允许 loopback（`127.0.0.1`、`::1`、`localhost`），给本机的 Ollama、LM Studio 和测试用的假服务。局域网 http：请求带 `allow_lan_http`（来自供应商档案的开关，默认关）时，私有地址段（`10/8`、`172.16/12`、`192.168/16`、`fc00::/7`、`fe80::/10`、`*.local`）也放行；macOS 的 Info.plist 加 `NSAllowsLocalNetworking`。主机名先解析，按解析出的地址判断，不按名字猜 |
| 重定向 | ybase 的 `os/net` 自己跟，最多 3 次；不从 https 跳到 http；**换了主机就去掉所有 `secret` 头**；POST 遇到 301/302/303 改成 GET，遇到 307/308 照原样 |
| TLS | 只用系统信任，没有任何跳过校验的路径。最低 TLS 1.2 |
| 截止时间 | 连接 15 s；整个请求的总时长由调用方给（必须给，没有“永远”）；流式和长轮询另有“空闲”截止：多久没收到一个字节（默认 60 s） |
| 上限 | 响应头 64 KB；响应体由调用方给，内存里最多 64 MB，更大的必须写文件（N8 的下载）；每个请求的在途数据 256 KB 信用，消费方没取走就暂停（`yc_http_pause`），不在内存里堆 |
| 并发 | 全局同时 32 个，同一个主机 6 个，排队最多 256 个，再多直接报“忙”。都是 ybase 的 `os/net` 的常量，带计数 |
| 取消 | `on_done` 恰好一次；取消之后不再有 `on_data`；删除线程、停用渠道、关掉功能时按归属（owner）一起取消 |
| 退出 | 先取消所有请求，等最多 2 s，curl 实现的进程组直接杀 |
| 无状态 | 没有 cookie、缓存、凭据存储；不做服务器的 HTTP 认证（`401` 原样交给调用方）。代理认证只允许系统用当前登录身份自动做（Windows 的 NTLM / Kerberos：WinHTTP 的自动登录策略；macOS 由系统处理）；要用户名密码的代理不支持，报 `PROXY` 并说明 |
| User-Agent | `ycode/<版本> (<平台>)`，调用方可以覆盖（个别 API 需要） |
| 日志 | 一行：方法、主机、路径（**不带查询串**：有的 API 把 key 放在查询串里）、状态、毫秒、字节、实现名。头一律不记 |

## N6 代理怎么选

1. 用户在设置里填了代理（新设置 `network.proxy`，空着就是“自动”）：用它，`NO_PROXY` 仍然生效。
2. 否则，core 捕获的环境里有 `HTTPS_PROXY` / `https_proxy` / `ALL_PROXY`：用它，配合 `NO_PROXY`。理由：agent CLI（Node）只认这些环境变量；它们能连上，ycode 也该能连上。
3. 否则用系统代理（macOS、Windows；包括 PAC）。Linux 没有这一层。

loopback 永远直连。环境变量在系统代理之前（12-11 定），让 ycode 和 agent CLI 走同一条路；代价是 shell 里留着一个失效的代理时 ycode 也跟着失败，所以 `PROXY`、`CONNECT` 类错误的说明里写明用了哪个代理、从哪来（设置 / 环境变量名 / 系统）。

## N7 错误分类

`on_done` 的 `err` 只有下面这些，界面和日志按类别说话，原文（`why`、`os_code`）附在后面：

| 类别 | 例子 | 暂时性？ |
|---|---|---|
| `YB_NET_OK` | | |
| `DNS` | 主机名解析不了 | 是 |
| `CONNECT` | 拒绝连接、网络不可达 | 是 |
| `PROXY` | 代理连不上、代理要认证 | 否（要改设置） |
| `TLS` | 证书不受信任、名字不对、握手失败 | 否 |
| `TIMEOUT` | 连接、总时长、空闲超时 | 是 |
| `TOO_LARGE` | 超过头或体的上限 | 否 |
| `PROTOCOL` | 响应格式错、重定向太多、https 跳 http | 否 |
| `CANCELLED` | 主动取消 | |
| `UNAVAILABLE` | 这个平台没有实现（Linux 的 wss），或 curl 找不到、太旧 | 否 |

HTTP 状态不是传输错误：4xx / 5xx 照常走 `on_head` 和 `on_data`，由调用方解读（API 的错误体有用）。暂时性错误的退避重试是调用方的事，ybase 的 `os/net` 提供一个公用的退避函数（0.5、1、2、5、10、30 s，带抖动），不自动重试，因为 POST 不一定能重放。

## N8 core/net：调用方用的接口

```c
/* core/net.h（草案）：都在 loop 上调用，回调也都在 loop 上 */
typedef struct {
    yc_http_req req;
    uint64_t owner;               /* 线程 id、渠道 id…，取消时按它找 */
    int total_ms, idle_ms;        /* 必填 */
    size_t max_body;              /* 必填 */
    const char *to_file;          /* 非 NULL：响应体写进这个临时文件（下载），写完改名由调用方做 */
} yb_net_req;

uint64_t yb_net_start(const yb_net_req *r, const yb_net_cb *cb, void *u);   /* 0：排不上（忙） */
void     yb_net_cancel(uint64_t id);
void     yb_net_cancel_owner(uint64_t owner);
void     yc_net_consumed(uint64_t id, size_t n);   /* 还信用 */
```

- **写文件的下载**（更新包）：数据块在 loop 上交给 IO 车道写盘，写完再还信用。下载的速度因此受磁盘约束，不会堆在内存里。
- **SSE**：`third_party/ybase/src/text/sse.c` 是纯函数：喂字节，吐事件（`event`、`data`、`id`），行尾支持 LF、CRLF、CR，多行 `data:` 用 `\n` 连起来，`:` 开头是注释，`retry` 忽略。一个事件最多 1 MB，超过就以 `TOO_LARGE` 结束这个流。文本任务的 http 后端在它上面解析 OpenAI 和 Anthropic 的事件。
- **NDJSON**（Ollama 的原生接口等）复用已有的 jsonl 切行。
- **长轮询**就是一个总时长较长、带空闲截止的普通请求，不占线程，所以不再需要 bot 文档里的 POLL 车道。
- **指标**（进 `RK_STATS`）：进行中、排队、按类别的错误数、收发字节、实现名、curl 版本。

## N9 WebSocket

接口沿用 [bot 渠道文档](../bot/channel-interface.md)的“WebSocket 客户端”一节里的 `os/wss.h` 和“三个实现必须一致的”几条（1 MB 消息、1 MB 发送队列、30 s 连接、自动回 pong、分片在这一层拼好、`close` 之后不再回调、证书校验失败就是失败）。本文改两处：

- **macOS 改用 `NSURLSessionWebSocketTask`**（macOS 10.15 起），不用 Network.framework。理由：和 HTTP 共用 NSURLSession 这一套，代理（含 PAC）和证书信任的行为与 HTTP 完全一致；Network.framework 对系统代理的支持要到很新的系统才明确。单条消息上限用它的 `maximumMessageSize`，ping 用 `sendPing`（12-11 定）。
- **代理、截止时间、日志、指标、按归属取消都走 ybase 的 `os/net`**，和 HTTP 是同一个宿主，不在渠道宿主里另写一份。

Windows 用 WinHTTP 的 WebSocket（`WinHttpWebSocketCompleteUpgrade`，Windows 8 起），和 HTTP 是同一个会话句柄、同一套代理。Linux 仍按原决定推后：libwebsockets（只开客户端）加 Mbed TLS 3.6，到做 Linux 实机时再引入；在那之前 `yc_wss_available()` 为假。

## N10 迁移现有的七处

| 哪里 | 换成 | 顺带改掉的 |
|---|---|---|
| `providers.c` 拉模型列表 | `yb_net_start`，收完整个体再解析 | 临时配置文件只剩 curl 实现内部用 |
| `quota.c` | 同上 | 不再占 NET 车道 |
| `modelmeta_state.c` | 同上 | |
| `login.c` 本机回调 | 同上（http loopback） | |
| `update.c` 检查 | 同上 | 去掉 `CURL` 宏和平台分支 |
| `update.c` 下载 | `to_file` | 下载期间不占池线程 |
| `files.c` `RK_NETIMAGE` | 同上 | 去掉 `YCODE_CURL_CMD` 和 `sh` 包装；测试改成本机假服务 |
| `mcptest.c` | 同上 | 不再自己解析 `curl -i` 的输出 |

迁完以后 NET 车道只剩 git 的网络操作和 `gh`，`yc_curl_get` / `yc_curl_req` 删掉。

## N11 测试

- **本机假服务** `tests/mock_net.py`（扩 `tests/mock_api.py` 或新写一个），提供：慢慢吐的 SSE、大体、头很慢、空闲很久、中途断开、4xx 带 JSON 体、gzip、压缩炸弹、重定向链、跨主机重定向（检查 key 有没有被带过去）、https 跳 http、自签证书的 https（必须连不上）、一个 HTTP CONNECT 代理（检查经环境变量和设置的代理）、ws 回声和服务端主动关闭。
- **一致性测试**（`tests/unit/`，不要窗口）：同一组用例对这个平台上的每一个实现各跑一遍（macOS 上是 NSURLSession 和 curl，Windows 上是 WinHTTP 和 curl，Linux 上是 curl），结果必须相同。这就是三份实现的差分测试。macOS 在本机跑，Windows 在 102windev 跑，Linux 在 Docker 里跑。
- **自动测不了的**，写成手动清单，第一次实现和改到实现时各过一遍：系统代理、PAC、公司根证书（在系统里装一个自签根，用 `mock_net.py` 的证书）、Windows 上 PATH 里有 Git 的 curl 时找到的是不是 System32 的那个。
- **fuzz**：`fuzz_sse`、`fuzz_httphead`；`fuzz_http`（服务端）不变。
- **自测**：文本任务的 http 后端对着假服务跑一次翻译（场景名到实现时定）；`RK_NETIMAGE` 的自测改用假服务。

## N12 步骤

| 步 | 内容 | 做到什么算完 |
|---|---|---|
| 0 | 验证没把握的平台行为（见下面“没验证的”），每个平台写一个最小程序 | 每条有结论，写回本文 |
| 1 | `base/url.c`、`os/http.h`、`http_curl.c`、ybase 的 `os/net`（宿主、SSE、头解析）、`mock_net.py`、一致性测试 | 三个平台都能用 curl 实现跑通一致性测试；fuzz 两个新 target |
| 2 | 模型 API 客户端和文本任务的 http 后端，见 [`agent/api-client.md`](../agent/api-client.md) | 那份文档的步骤 |
| 3 | `http_mac.m` | macOS 上两个实现的一致性测试相同；手动清单过一遍 |
| 4 | `http_win.c` | 102windev 上两个实现相同；手动清单过一遍 |
| 5 | 迁移 N10 的七处，删 `yc_curl_*`、`YCODE_CURL_CMD` | 相关自测、全量 `tests/run.sh` 通过 |
| 6 | `wss_mac.m`、`wss_win.c`（随 bot 飞书那一步做） | ws 的一致性用例在两个平台相同 |

第 2 步依赖第 1 步，第 3、4 步互不依赖。做完第 1 步翻译就能直连，不必等原生实现。

## 没验证的（第 0 步要逐条落实）

下面是凭记忆的判断，没写代码验证：

- WinHTTP：`WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY` 的最低系统版本和它对 PAC、WPAD 的实际行为；`WINHTTP_OPTION_DECOMPRESSION`、HTTP/2 开关的最低版本；WebSocket 接口在 Windows 10 上的二进制消息、ping/pong 和消息大小。
- NSURLSession：开发构建（不在 `.app` 里）是否受 ATS 管；`suspend` 作为背压在流式响应上是否真的会停止读 socket；`NSURLSessionWebSocketTask` 在系统代理和 PAC 下的行为、`maximumMessageSize` 的上限。
- curl：`--suppress-connect-headers`（7.54）、`--no-progress-meter`（7.67）的版本，以及 Windows 10 各个版本实际带的 curl 版本；Schannel 版 curl 的 `--compressed` 是否可用。
- macOS `/usr/bin/curl` 对钥匙串里自定义根证书的态度（只影响第 1、2 步在 macOS 上的临时表现）。

## 定下来的（2026-12-11，用户）

| 问题 | 定的 | 在哪 |
|---|---|---|
| 局域网 http | 允许：供应商档案上的开关（默认关），只放行私有地址段 | N5 |
| 环境变量的代理和系统代理 | 环境变量优先 | N6 |
| 代理认证 | 只允许系统用当前登录身份自动认证；用户名密码的代理不支持 | N5 |
| macOS 的 WebSocket | `NSURLSessionWebSocketTask`，替换 11-30 的 Network.framework | N9 |
| 目录 | 新目录 ybase 的 `os/net`，URL 解析下沉到 `base/url.c`；CLAUDE.md 选型表加 HTTP 一行（实现第 1 步时一起改） | N2 |
