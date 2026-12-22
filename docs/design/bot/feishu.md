# 飞书渠道：长连接

> **12-23 改**：暂停，不取消（[第 21 批](../../plans/21-bot-assistant.md)）。

[设计总览](../README.md) · 计划：[第 6 批](../../plans/06-bot.md)第 4 步 · 同组：[渠道接口](channel-interface.md)、[渠道一览和安全](channels-security.md)

**决定（2026-11-30）**：飞书用开放平台的 WebSocket 长连接接，不用“收件箱加中转”。用户零部署、不需要公网地址。

> **这份文档里飞书一侧的细节（地址、字段名、帧格式、时限）是凭对官方文档和官方 SDK 的记忆写的，没有联网核对。** 开工的第一件事是把官方 SDK（`larksuite/oapi-sdk-go` 的 `ws` 目录，或 Node SDK 的 `WSClient`）取到 `sources/` 下，对着它逐项核这份文档，不一致的直接改这里。只参考协议，不复用代码。

## 用户要做的

1. 在飞书开放平台建一个**企业自建应用**，开启机器人能力。
2. 事件订阅方式选“使用长连接接收事件”，订阅“接收消息”；要在卡片上点按钮批准的，再订阅卡片回调。
3. 申请收发消息的权限，发布应用。
4. 把 App ID 和 App Secret 贴进 ycode 的渠道设置。
5. 在飞书里给机器人发一条私信；ycode 显示“这个人想当主人”，**在桌面上确认**（和 Telegram 一样）。

配置项（[接口](channel-interface.md)的 `fields`）：App ID（文字）、App Secret（密钥）、域（选择：飞书 / Lark）、代理（文字，可空）。

## 连接

```
START
  └─► HTTP  POST <域>/callback/ws/endpoint   {AppID, AppSecret}
        └─► HTTP_DONE  { URL: "wss://…?device_id=…&service_id=…",
                         ClientConfig: { PingInterval, ReconnectCount, ReconnectInterval, ReconnectNonce } }
              └─► WS_CONNECT URL
                    └─► WS_OPEN ─► STATE 已连接；TIMER 心跳(PingInterval)
                          ├─ TIMER 心跳 ─► WS_SEND ping 帧；再设 TIMER
                          ├─ WS_MESSAGE ─► 解帧（见下）
                          └─ WS_CLOSED ─► STATE 出错（宿主退避后重新 START）
```

- 取连接地址的那一步失败：凭据不对 → `STATE` 凭据无效（不重试）；别的错 → `STATE` 出错（宿主退避）。
- 连接地址是一次性的：每次重连都重新取。
- 服务端在 pong 里可能带新的 `ClientConfig`，心跳间隔跟着改。
- 退避用宿主的规则（1、2、4…60 秒加随机偏移）；服务端给的 `ReconnectInterval` 更长时用它的。
- 没有心跳回应、或超过两个心跳间隔没有任何消息：宿主的看门狗断开重来。
- `WAKE`（系统唤醒、网络变化）：直接断开重连。

## 帧

每条 WebSocket 消息是二进制的，内容是一个 protobuf 消息：

| 字段号 | 名字 | 类型 | 用途 |
|---|---|---|---|
| 1 | SeqID | uint64 | |
| 2 | LogID | uint64 | |
| 3 | service | int32 | 连接地址里的 `service_id` |
| 4 | method | int32 | 0 控制帧（ping / pong），1 数据帧 |
| 5 | headers | 重复的 {key, value} | `type`、`message_id`、`sum`、`seq`、`trace_id` 等 |
| 6 | payload_encoding | string | |
| 7 | payload_type | string | |
| 8 | payload | bytes | 数据帧里是事件的 JSON |
| 9 | LogIDNew | string | |

- **控制帧**：`headers.type` 是 `ping` 或 `pong`。
- **数据帧**：`headers.type` 是 `event`（事件）或 `card`（卡片回调）。
- **分包**：`sum` 大于 1 时，一个事件分成几帧，按 `message_id` 归组、按 `seq` 排序，凑齐后拼起来再解析。
- **回执**：每个数据帧处理后要回一帧：头照原样，`payload` 是 `{"code":200}`。有时限（记的是 3 秒）；超时飞书会重推。

### protobuf 的最小编解码

只需要 varint、带长度前缀的字段、嵌套消息这三样，不引入 protobuf 库。

- 放在 `third_party/ybase/src/base/pbwire.c`：纯函数，读是“给一段字节，逐个吐出（字段号，类型，值或切片）”，写是往缓冲里追加一个字段。不认识的字段跳过。
- 长度一律和剩余字节比对；嵌套只有一层（headers）。
- 单元测试 `test_pbwire` 加 fuzz（并入 `fuzz_feishu`，再单独一个 `fuzz_pbwire`）。

### 适配器里的上限

| 项 | 上限 | 到了以后 |
|---|---|---|
| 一帧 | 1 MB（宿主的 WebSocket 消息上限） | 连接以错误关闭 |
| 同时在拼的分包事件 | 8 个 | 丢最旧的那一组（飞书会重推） |
| 一个事件拼起来 | 1 MB | 丢弃，仍然回执（否则会一直重推） |
| 分包等齐的时间 | 10 秒 | 丢弃这一组 |
| headers 的个数 | 32 | 多的忽略 |

## 回执和处理的顺序

飞书要求几秒内回执，而一次 agent 运行要几分钟，所以**回执不等运行**：

1. 收到数据帧，解析成标准事件。
2. 发出 `EVENT` 动作。bot 核心在同一轮 loop 里把它写进 `bot_events`（`key` 唯一，重复的直接丢）。
3. 同一次 `input` 里发出回执帧（`WS_SEND`）。

回执的意思只是“收到了、记下了”。之后运行出错、过期、被拒，都由 bot 核心经发消息接口告诉对方，和飞书的重推无关。写库失败时不回执，让飞书重推。

**去重的 key**：事件 JSON 的 `header.event_id`。飞书重推的事件 `event_id` 不变，所以重推不会重跑。

## 事件 → 标准事件

收消息事件（`im.message.receive_v1`，事件 JSON 的 2.0 结构）：

| 标准事件 | 取自 |
|---|---|
| `key` | `header.event_id` |
| `at` | `event.message.create_time` |
| `from_id` | `event.sender.sender_id.open_id` |
| `from_bot` | `event.sender.sender_type` 不是 `user` |
| `place` | `event.message.chat_id` |
| `place_kind` | `event.message.chat_type`：`p2p` 私聊，`group` 群 |
| `thread` | `event.message.root_id`（话题或回复链，可空） |
| `mentions_me` | `event.message.mentions` 里有这个机器人 |
| `text` | `event.message.content`（它本身是一段 JSON 字符串）里的 `text`；去掉 @ 机器人的占位符（`@_user_1` 这种） |
| `files` | 图片、文件消息：只带类型和取它要用的 key，不下载 |
| `ref` | `event.message.message_id`（答复时用） |

- 只处理文本、富文本（取出纯文字）、图片、文件。别的消息类型（表情、卡片、合并转发）：`kind` 标成“其他”，bot 核心忽略。
- 发的人的名字不在事件里：要名字时另调一次用户信息接口并缓存；拿不到就用 `open_id` 的后几位。**名字只用于显示，判断成员只看 `open_id`。**
- 机器人自己的 `open_id` 在连接后调一次机器人信息接口取到并 `SAVE`，用来判断 `mentions_me`。
- 机器人被拉进群、被移出群的事件：只更新渠道卡片上的状态，不触发运行。

## 发消息

都是普通的 HTTP 动作，经 `curl`：

| 做什么 | 接口 | 说明 |
|---|---|---|
| 换令牌 | `POST /open-apis/auth/v3/tenant_access_token/internal` | 用 App ID 和 Secret 换 `tenant_access_token`，约 2 小时有效。到期前 5 分钟换新的；令牌 `SAVE` 下来，重启不用马上再换。接口回“令牌无效”时换一次再重发 |
| 答复 | `POST /open-apis/im/v1/messages/<message_id>/reply` | 回在原消息下面。群里有话题时留在话题里 |
| 主动发 | `POST /open-apis/im/v1/messages?receive_id_type=chat_id` | 定时任务往某个聊天发、`reply` 工具在没有原消息时用 |
| 发文件 | 先上传得到 key，再发文件消息 | 单个 10 MB 封顶（bot 的上限） |
| 幂等 | 请求体里的 `uuid` | 填发件箱的答复号。重试不会发出两条 |

- **格式**：第一版答复用一张只有 Markdown 元素的消息卡片（飞书的卡片 Markdown 是一个子集）；转换函数只做三件事：代码块和行内代码原样、表格降成文字、不认的语法去掉标记。失败或超长时退回纯文本。
- **长度**：超过单条上限时按段落拆成几条；总量超过 32 KB 截断并注明（bot 核心的规则）。
- **限频**：接口回限频时 `SENT` 暂时失败，发件箱按它的间隔重试。
- 出错的分类：凭据或权限不够 → 永久失败，渠道卡片上写明缺哪个权限；网络、限频、5xx → 暂时失败。

## 批准和提问（卡片按钮）

能力位 `BUTTONS`。

1. `SEND_PROMPT` → 发一张卡片：标题、详情（截到 1 KB）、每个选项一个按钮。按钮的值里带提问号和选项号。
2. 用户点按钮 → 长连接上来一个 `card` 类型的数据帧 → 适配器发出 `ANSWER`（提问号、选项、点的人的 `open_id`），并在回执里带上要显示的提示。
3. bot 核心检查点的人是不是**主人**（成员不能替主人批准），是才变成 `CMD_PERMISSION`。
4. 结果出来后把卡片更新成“已批准 / 已拒绝 / 已过期”（能力位 `EDIT`），按钮去掉，避免再点。

没开卡片回调时：退回“编号的文字 + 回一个数字”，和没有 `BUTTONS` 的渠道一样。

## 飞书特有的注意点

- **只有企业自建应用能用长连接**；商店应用不行。设置页的说明里写明。
- **同一个应用开多条连接时，每个事件只发给其中一条**（不是广播）。同一个飞书应用配在两台机器的 ycode 上，消息会随机落到其中一台。渠道卡片上提示“一个应用只配在一台机器上”；ycode 自己保证同一个数据目录里一个应用只连一条。
- **飞书和 Lark 是两个域**，接口路径相同、域名不同；配置里选。
- 群里只响应 @ 机器人的消息（bot 核心的规则，`mentions_me`）。飞书本身也可以配成只推 @ 的消息，两层都有。
- 事件里的 `open_id` 是按应用隔离的：换一个应用，同一个人的 `open_id` 不同。成员表按“渠道实例 + open_id”存。

## 落地顺序

1. 先各写一个最小的连接程序，验证 Network.framework 和 WinHTTP 的 WebSocket 够用（见[接口](channel-interface.md)“没验证的”）。然后 `os/wss_macos.m` 和宿主的 WebSocket 动作；用本地的 ws 服务测通，再验证证书校验（好证书通过、自签的被拒）。
2. `pbwire.c`、帧的编解码、心跳和回执；`tests/mock_feishu.py`（假的取地址接口、ws 服务、发消息接口）。
3. 收消息 → 标准事件 → 答复（纯文本）。自测 BOTFS：非成员被拒、成员的消息开会话、答复送达、重推的事件不重跑、断线后自动重连、凭据无效时不重试。
4. 卡片 Markdown、长消息拆分、文件。
5. 卡片按钮做批准。
6. 用真实的飞书应用手动跑一遍（收发、断网重连、合盖再开、点按钮）。
7. `os/wss_win.c`，在 102windev 上验证。Linux 的实现（libwebsockets 加 Mbed TLS）等做 Linux 实机时再做，在那之前 Linux 上飞书置灰。

## 没验证的（开工前逐项核对）

- 取连接地址的接口路径、请求和响应的字段名。
- 帧的 protobuf 字段号和类型；控制帧和数据帧的 `method` 取值；ping 帧要不要带 `service`。
- 回执的时限和回执体的确切格式；卡片回调的回执里怎么带提示。
- 分包的 `sum` / `seq` 是从 0 还是从 1 起。
- 卡片回调现在是不是和事件走同一条长连接、事件名是什么。
- 每个应用的连接数上限；“只发给其中一条”的确切规则。
- 发消息接口的 `uuid` 幂等的有效期；卡片 Markdown 支持的语法范围；单条消息的长度上限。
- Network.framework 和 WinHTTP 的 WebSocket 对二进制消息、自动 pong、消息大小上限、系统代理的行为（[接口](channel-interface.md)的传输一节）。
