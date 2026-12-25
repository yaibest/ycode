# bot 渠道：通用接口、适配器、传输

> **12-23 改**：新渠道（飞书、GitHub）暂停；登记表、`fields`、主人的地址 12-23 补上了（[bot 重做](assistant.md) BT11，实现在 [`docs/bots.md`](../../bots.md) 的“渠道”）。和下面不同的：名字和说明也在 `yc_channel_kind` 里；请求头只有 `auth` 一个；请求体里的密钥要 `body_secret` 才填；事件多了 `reply_to`、`quotes`，`SENT` 多了 `msg`。能力位、WebSocket、`ACK`、定时还没有。
>
> **12-25 改**（第 29 批）：有附件了。多了输入 `FETCH`（一个文件的引用）、`SEND_FILE`，动作 `FETCHED`；`HTTP` 动作能写“结果存成文件”和“体是这个文件加上这些表单字段”，路径都由宿主定，适配器看不到。大小上限写在 `yc_channel_kind` 里（`take_max`、`file_max`、`picture_max`）。见 [bot 补全](reach.md) BR4。
>
> 同一天（BR5）：有 WebSocket 了，输入 `WS_OPEN`、`WS_MESSAGE`、`WS_CLOSED`，动作 `WS_OPEN`、`WS_SEND`、`WS_CLOSE`；`TIMER` 也有了，每个渠道 4 个。渠道可以带一个扫码的状态机（`yc_ch_signup`），它多两个动作：`SIGN`（显示这个地址，或者怎么结束的）和 `FIELD`（一个配置项的值）。能力位、`ACK`、`WAKE` 仍然没有。

[设计总览](../README.md) · 计划：[第 6 批](../../plans/06-bot.md)第 3 步 · 同组：[bot](bot.md)、[飞书](feishu.md)、[渠道一览和安全](channels-security.md)

**要求（2026-11-30）**：渠道抽象成“通用接口 + 适配器”，以后能做成插件。

## 三层

```
┌─────────────────────────────────────────────────────────────────┐
│ bot 核心（core/bot/）  和渠道无关                                │
│ 成员检查 · 去重 · 过期 · 限速 · 会话对应 · 合并成一轮 · 发件箱    │
└───────────────▲─────────────────────────────┬───────────────────┘
        标准事件 │                             │ 标准动作（答复、提问、确认）
┌───────────────┴─────────────────────────────▼───────────────────┐
│ 渠道宿主（core/bot/chanhost.c）  每个启用的渠道一个实例           │
│ 执行适配器要的动作 · 上限 · 退避重连 · 代理 · 密钥 · 状态         │
└───────▲──────────────────────────────────────────────┬──────────┘
   输入 │（传输上发生的事、时钟、要发的东西）            │ 动作（发请求、发帧、定时、出事件）
┌───────┴──────────────────────────────────────────────▼──────────┐
│ 适配器（core/bot/ch_<名>.c）  每个渠道一个，纯逻辑                │
│ telegram · feishu · github · inbox · （以后：外部进程）           │
└─────────────────────────────────────────────────────────────────┘
        宿主手里的传输：http（curl）· 长轮询 · wss · gh
```

分工的原则只有一条：**适配器不做 I/O**。它不开套接字、不起子进程、不读时钟、不读写文件、不碰数据库。它只是一个状态机：收到一条输入，返回一串动作。网络、定时、存储都是宿主替它做的。

这样得到四样东西：

1. **每个适配器都能脱离网络测试和 fuzz**：喂输入、比对动作。
2. **安全规则写一次**：谁能触发、限速、去重都在 bot 核心，适配器绕不过去，因为它根本没有“开会话”这个动作。
3. **重连、退避、代理、上限写一次**，每个渠道行为一致。
4. **插件化只是换一种宿主**：输入和动作本来就是纯数据，序列化成 JSON 行经 stdin / stdout 发给一个外部进程，它就是一个插件（见最后一节）。

## 适配器接口

```c
/* core/bot/channel.h */
typedef struct yc_channel_kind {
    const char *id;                 /* "telegram"、"feishu"、"github"、"inbox" */
    uint32_t caps;                  /* 见下面的能力位 */
    yc_ch_limits limits;            /* 一条消息的最大字节数、单个文件的最大字节数、每秒最多几条 */
    const yc_ch_field *fields;      /* 配置项的描述，设置页按它画表单 */
    int nfields;

    void *(*open)(const yc_ch_config *cfg, const yc_ch_saved *saved);
    void  (*close)(void *st);
    void  (*input)(void *st, const yc_ch_input *in, yc_ch_out *out);
} yc_channel_kind;
```

- `open` 拿到配置和上次存下的小状态（游标、缓存的令牌），只分配内存。
- `input` 是唯一的入口。`out` 是宿主提供的、有上限的动作缓冲（一次输入最多 64 个动作，超了宿主当作适配器出错）。
- 字符串和字节都是“指针 + 长度”，只在这次调用期间有效；适配器要留的自己复制。
- 新渠道 = 一个 `ch_<名>.c`、在登记表里加一行、一个 fuzz target、一个 `.ftl` 段。不改 bot 核心，不改宿主，不改设置页。

### 输入

| 输入 | 带什么 | 什么时候 |
|---|---|---|
| `START` | 现在的时间 | 渠道启用、或宿主退避结束后重来 |
| `STOP` | | 渠道停用、bot 暂停、core 退出 |
| `TIMER` | 定时器号 | 适配器自己要的定时到了 |
| `HTTP_DONE` | 请求号、状态码、响应体（有上限）、是否超时或被取消 | 它要的 HTTP 请求结束 |
| `WS_OPEN` | | WebSocket 握手完成 |
| `WS_MESSAGE` | 字节、是文本还是二进制 | 收到一条完整的消息 |
| `WS_CLOSED` | 关闭码、原因 | 连接断了（含握手失败） |
| `SEND_REPLY` | 答复号、来源引用、文字、可选的文件 | bot 核心的发件箱要发一条答复 |
| `SEND_PROMPT` | 提问号、来源引用、标题、详情、选项 | 待答的请求要发到渠道 |
| `ACK` | 事件 id、状态（收到 / 完成 / 拒绝 / 过期） | 事件的状态变了（要回执的渠道用） |
| `WAKE` | | 系统从睡眠恢复、或网络变了 |

每条输入都带 `now`（core 的时钟）。适配器不调 `time()`。

### 动作

| 动作 | 带什么 | 宿主怎么做 |
|---|---|---|
| `HTTP` | 请求号、方法、URL、头、体、超时、`long`（长轮询）、`auth`（无 / 填入密钥 / 经 `gh`） | 普通请求走 NET 车道的 `curl -K`；`long` 的走 POLL 车道；`gh` 的起 `gh api` |
| `WS_CONNECT` | URL、头 | `os/wss` 建连接 |
| `WS_SEND` | 字节、文本还是二进制 | 进这个连接的发送队列 |
| `WS_CLOSE` | | 关连接 |
| `TIMER` | 定时器号、多少毫秒后；0 是取消 | `uv_timer` |
| `EVENT` | 一条标准事件 | 交给 bot 核心 |
| `ANSWER` | 提问号、选了哪一项、谁答的 | 交给 bot 核心（它检查是不是主人） |
| `SENT` | 答复号或提问号、成功 / 暂时失败 / 永久失败、原因 | 发件箱据此标完成、重试或放弃 |
| `STATE` | 已连接 / 连接中 / 凭据无效 / 出错，加一句原因 | 进渠道的状态，界面上显示；“出错”触发宿主的退避 |
| `SAVE` | 键、值（小，各有上限） | 存进 `bot_channels.state`，下次 `open` 时给回来 |

**没有的动作就是做不了的事**：适配器不能开会话、不能批准请求、不能改成员、不能读文件、不能起任意进程。

### 标准事件

```c
typedef struct yc_bot_event {
    yc_str key;            /* 来源自己的唯一 id，去重用 */
    int64_t at;            /* 来源给的发送时间 */
    yc_str from_id, from_name;
    bool from_bot;         /* 机器人发的：bot 核心一律忽略 */
    yc_str place;          /* 聊天 / 群 / issue 的 id */
    int place_kind;        /* 私聊 / 群 / 话题 */
    yc_str thread;         /* 话题或回复链的 id，可空 */
    bool mentions_me;      /* 群里是否 @ 了这个 bot */
    int kind;              /* 消息 / 停止 / 其他（忽略） */
    yc_str text;           /* 纯文本，已去掉 @ 自己的那一段 */
    yc_ch_file files[4];   /* 附件：名字、大小、取它要用的引用；不带内容 */
    yc_str ref;            /* 不透明的来源引用，答复时原样给回适配器 */
} yc_bot_event;
```

适配器只负责把各家的格式翻成这个结构，**不做任何判断**：不看是不是成员，不看有没有 @，不限速。那些都是 bot 核心按同一套规则做的（[`channels-security.md`](channels-security.md)）。

### 能力位

渠道之间的差别如实声明，bot 核心和界面按它决定怎么做，不假装每个渠道都一样：

| 位 | 含义 | 没有时 |
|---|---|---|
| `BUTTONS` | 能发带按钮的消息 | 提问发成编号的文字，回答是回一个数字 |
| `FILES_OUT` / `FILES_IN` | 能发 / 收文件 | `reply` 工具的文件参数报错 / 附件只在文字里提一句 |
| `EDIT` | 能改已发的消息 | 进度不更新，只在结束时发答复 |
| `THREADS` | 有话题或回复链 | 一个聊天对应一个会话 |
| `MARKDOWN` | 认哪一种富文本（值是方言） | 发纯文本 |
| `GROUPS` | 能进群 | 只有私聊 |
| `NEEDS_ACK` | 事件要回执 | 不发 `ACK` |

### 配置项的描述

```c
typedef struct { const char *key; int label; int kind; bool required; const char *const *choices; } yc_ch_field;
/* kind：文字 / 密钥 / 选择 / 开关。label 是 .ftl 里的 id。 */
```

设置页的渠道卡片按 `fields` 画表单，不为每个渠道手写界面。标了“密钥”的项存进 `bots.json`（0600），窗口只拿到“已填”的提示；适配器在 `HTTP` 动作里用占位符引用密钥（`auth` 字段，或头里的 `{secret:app_secret}`），**由宿主在写 `curl` 配置文件时填入**。所以密钥的明文不经过适配器的输出、不进日志。

## 宿主

`core/bot/chanhost.c`，每个启用的渠道一个实例，全部在 core 的 loop 上跑（适配器的 `input` 很轻，是纯计算）。

| 职责 | 规则 |
|---|---|
| 执行动作 | 见上表。请求号、定时器号是适配器自己编的，宿主只在这个实例里解释 |
| 上限 | HTTP 响应体 1 MB；WebSocket 一条消息 1 MB；发送队列 1 MB；每个实例同时最多 4 个 HTTP 请求、1 条 WebSocket、8 个定时器；`SAVE` 的值每个 4 KB、共 16 个键。超了：截断并当作出错，或拒绝这个动作并记一次 |
| 退避重连 | **集中在宿主**。适配器报 `STATE` 出错或连接断开后，宿主按 1、2、4…60 秒加随机偏移退避，然后发 `START`。连上并稳定 60 秒后退避清零。“凭据无效”不重试，等用户改配置 |
| 看门狗 | 长轮询 90 秒没回、WebSocket 超过适配器声明的间隔两倍没有任何消息：断开重来 |
| 睡眠和网络变化 | 收到系统唤醒就给每个实例发 `WAKE`，并主动断开重连（旧连接多半已经死了但还没报错） |
| 代理 | 每个渠道一个可选的代理设置；不填就用捕获到的环境（`https_proxy` 等）。Telegram 在有些网络里必须走代理，飞书通常不用，所以是按渠道的 |
| 截止和取消 | 每个 HTTP 动作有超时（适配器给，宿主封顶 120 秒，长轮询 90 秒）；`STOP`、渠道停用、core 退出时全部取消，受 2 秒退出上限约束（C4） |
| 计数 | 收到的事件数、发出的答复数、重连次数、被上限拒绝的动作数，进指标，自测能断言 |
| 状态 | 每个渠道的状态是摘要的一部分，设置页的卡片和托盘菜单都从摘要读 |

适配器出错（动作超限、`input` 里的断言在发布构建里降级）时，宿主关掉这个实例并把渠道标成出错，不影响别的渠道和 core。

## 传输

> 2026-12-11：网络层（HTTP、流式、WebSocket）单独设计，见 [`os/network.md`](../os/network.md)（12-11 定），以那里为准：HTTP 改走 ybase 的 `os/net` + 各平台原生实现，长轮询不再需要 POLL 车道，macOS 的 WebSocket 改用 `NSURLSessionWebSocketTask`。WebSocket 客户端 12-11 已做（macOS、Windows；`third_party/ybase/src/os/ws.h`，渠道宿主直接用它，`docs/network.md`），Linux 仍推后。

| 传输 | 用什么 | 给谁用 | 状态 |
|---|---|---|---|
| HTTP 请求 | `curl -K` 子进程，NET 车道 | 所有渠道的发消息、换令牌 | 已有（`providers.c` 的做法） |
| 长轮询 | 同上，POLL 车道，每个渠道一个位置 | Telegram、收件箱 | 新 |
| `gh` | `gh api` 子进程 | GitHub | 已有 `gh` 的调用 |
| WebSocket（TLS） | `third_party/ybase/src/os/wss_<平台>`：macOS、Windows 用系统的，Linux 用 vendored 库 | 飞书；以后 Slack | 新，见下 |

### WebSocket 客户端：`os/wss`

**决定（2026-11-30）**：macOS 和 Windows 用系统自带的；Linux 用 vendored 的现成 C 库（libwebsockets 加 Mbed TLS）。上面只有一个接口。

平台层的一个新能力，文件照“能力_平台”命名：

```c
/* third_party/ybase/src/os/wss.h */
yb_wss *yc_wss_connect(const char *url, const yc_wss_opts *opts, const yc_wss_cb *cb, void *user);
bool    yc_wss_send(yb_wss *w, const void *data, size_t n, bool binary);   /* false：发送队列满了 */
void    yc_wss_close(yb_wss *w);                                           /* 之后不再有回调 */
/* 回调：on_open、on_message（完整的一条）、on_closed（码、原因）。可能在别的线程上调用。 */
```

三个实现必须表现一致的（写进 `wss.h` 的注释，测试对着它）：

- 协议层的 ping 自动回 pong；分片在这一层拼好，上面只看到完整的消息。
- 一条消息超过 1 MB 就以错误关闭；发送队列 1 MB，满了 `yc_wss_send` 返回 false。
- 连接 30 秒截止；`yc_wss_close` 之后不再有任何回调。
- 证书校验失败就是连接失败。**没有“忽略证书错误”的开关。**
- 回调可能来自别的线程：渠道宿主一律用 `uv_async` 转回 core 的 loop，数据块转交所有权。三个实现都按“可能在别的线程”对待，宿主不为某个平台写特例。

| 平台 | 实现 | 证书和代理 | 什么时候做 |
|---|---|---|---|
| macOS | Network.framework（`nw_connection` 加 WebSocket 协议选项），`wss_macos.m` | 系统的证书信任、系统代理（含 PAC） | 飞书那一步，先做 |
| Windows | WinHTTP 的 WebSocket 接口，`wss_win.c` | 系统证书存储、系统代理 | 飞书那一步，在 102windev 上验证 |
| Linux | vendored libwebsockets（只开客户端）加 Mbed TLS（3.6 LTS 一线），`wss_linux.c` | 根证书读系统的证书文件（`/etc/ssl/certs/ca-certificates.crt` 等常见位置，或 `SSL_CERT_FILE`），取不到就连接失败；代理用环境变量 | **推后到做 Linux 实机时**。在那之前 Linux 构建里 `yc_wss_available()` 为假，需要它的渠道置灰并说明原因 |

为什么不三个平台统一用库：

- **证书信任和代理是自带 TLS 库最麻烦、最容易出安全问题的部分**。飞书的用户多在公司网络里：公司自己装的根证书、系统代理、PAC，系统接口直接认；自带库要逐个平台取根证书，PAC 基本做不了。
- **现在不引入任何新依赖**。发布和实跑的是 macOS 和 Windows；两个库等做 Linux 时再 vendored。这两个平台上 TLS 的安全更新跟着系统走。
- 不增加 app 体积。

代价，以及怎么管住：

- **三套实现**。接口小，每套几百行；上面列的“必须表现一致的”几条各有测试，同一组用例（本地的 ws 服务：正常收发、大消息、分片、服务端 ping、服务端主动关、半路断开、握手被拒）在每个平台各跑一遍。
- **Linux 那套最晚写、测得最少，又是自己管证书的那一套**：做的时候加一条专门的测试，自签证书的服务端必须连不上。
- 线程模型不同已经由“宿主一律转回 loop”抹平。

**什么时候回头改成统一**：远程模式要做的时候。它需要 core 当 TLS 服务端，Mbed TLS 三个平台都得带；那时统一用库的额外成本接近零，三套实现反而多余。接口在 `os/wss.h` 后面，换实现不动上层。远程模式的 TLS 选型本身仍然推迟。

#### Linux 用的两个库（到时候 vendored）

| 用途 | 选择 | 许可证 | 为什么 |
|---|---|---|---|
| TLS | Mbed TLS，3.6 LTS 一线 | Apache-2.0 | 纯 C、CMake、为嵌入设计、体积小。不选 4.0：它刚把加密部分拆到另一个仓库（TF-PSA-Crypto）、不兼容 3.x |
| WebSocket | libwebsockets，只开客户端 | MIT | 握手、帧、代理都现成；能挂在已有的 libuv loop 上；TLS 后端可以选 Mbed TLS |

备选：libwebsockets 裁剪后太大或搭配不顺时换成 wslay（MIT，只做帧）加 Mbed TLS，握手和代理的 CONNECT 自己写，要有 fuzz target。

没有选 libcurl 的 WebSocket：查到 8.17 的文档仍把它标为实验性接口，之后是否转正没能确认。HTTP 请求继续用 `curl` 子进程，三个平台都不动。

vendored 那一步要做完再写进 CLAUDE.md 的选型表、`docs/structure.md` 和 `NOTICE`：对着所用版本的 LICENSE 文件确认许可证（上表是按记忆写的）；确认两个库的版本搭配和“挂在外部 libuv loop 上”的用法；Linux 的静态库构建；体积；更新脚本。

#### 没验证的

Network.framework 和 WinHTTP 自带 WebSocket 客户端是凭记忆的判断，没有写代码验证，尤其是：二进制消息、自动回 pong、单条消息的大小上限怎么设、系统代理和 PAC 下的行为、最低系统版本（ycode 的下限是 macOS 11、Windows 10）。**飞书那一步开工时先各写一个最小的连接程序验证**；哪个平台不行，那个平台就改用 Linux 的那套库，接口不变。

## 各渠道落到接口上是什么样

| 渠道 | 状态机（简化） |
|---|---|
| Telegram | `START` → `HTTP`（`getUpdates`，长轮询 50 秒）→ `HTTP_DONE` → 若干 `EVENT` + `SAVE`（游标）→ 再 `HTTP` |
| 飞书 | `START` → `HTTP`（取连接地址）→ `WS_CONNECT` → `WS_OPEN` → `TIMER`（心跳）→ `WS_MESSAGE` → `WS_SEND`（回执）+ `EVENT`；见 [`feishu.md`](feishu.md) |
| GitHub | `START` → `TIMER`（60 秒）→ `HTTP`（经 `gh`，通知列表）→ `EVENT` |
| 收件箱 | `START` → `HTTP`（`/poll`，长轮询）→ `EVENT`；`ACK` → `HTTP`（`/ack`） |

Telegram 是第一个适配器，接口和宿主随它一起落地；所以**第 3 步就按这份接口写**，不先写一个 Telegram 专用的版本再抽象。

## 测试

- **适配器的回放测试**（单元测试，不需要网络）：一份“输入 → 期望的动作”的脚本文件，每个渠道几份（正常收发、断线重连、凭据无效、重复的事件、超长消息）。
- **每个适配器一个 fuzz target**：随机的输入序列加随机的响应体和帧，断言不崩、动作不超限。`fuzz_telegram`、`fuzz_feishu`、`fuzz_ghnotify`、`fuzz_inbox`。
- **宿主的测试**：一个假适配器（`ch_test.c`，只在测试构建里）去撞每一条上限和退避规则。
- **端到端**：`tests/mock_telegram.py`、`tests/mock_feishu.py`（一个本地的 ws 服务加假的开放平台接口）；自测 BOTTG、BOTFS。测试时 `os/wss` 允许连不加密的 `ws://127.0.0.1`（只在 `YCODE_SELFTEST` 构建里）。

## 以后做成插件

现在不做，但接口按能做来定。到时候加的只是一个适配器 `ch_ext.c`：

- 它起一个外部进程，把每条输入序列化成一行 JSON 写进它的 stdin，从 stdout 读回一行行动作。和 ACP 驱动 agent 是同一种做法，`yc_channel_kind` 的 `id`、`caps`、`limits`、`fields` 来自插件启动时的一条自我描述。
- 上限、退避、代理、成员检查、发件箱都还在宿主和 bot 核心里，插件拿不到别的渠道的东西，也没有“开会话”的动作。
- 因为适配器不做 I/O，内置的和外部的走的是同一套输入和动作，不会出现“内置的能做、插件做不了”的后门。

到那时要另外定的（现在不展开）：

- 插件是用户机器上的第三方程序，要像运行配置那样确认信任、按哈希记住。
- 它会拿到自己那个渠道的密钥：改成“宿主填入、插件只写占位符”就可以连密钥都不给它（现在的 `auth` 占位符已经是这个形状）。
- 协议的版本号和能力协商。
- 内置适配器要不要也挪到进程外（隔离更好，多一个进程）。

为了不堵这条路，现在就守住三条：**输入和动作里的每一项都能序列化**（没有回调、没有句柄；指针只指向这次调用里的字节）；**适配器之间不共享状态**；**新能力一律加成能力位或新的输入、动作种类，不加旁路**。
