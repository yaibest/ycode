# 第 29 批：bot 补全

[计划总览](README.md) · 设计：[bot 补全](../design/bot/reach.md)（BR1–BR10） · 飞书协议：[`feishu.md`](../design/bot/feishu.md)

**状态**：2026-12-25 立项并开工，分支 `ycode/bot-reach-29-489`。

## 目标

做完以后这六句话都成立，每句都能当场演示：

1. 问它“上个月那个部署问题怎么解决的”，它翻得出来。
2. 教过一次的做法，换个新对话它还会。
3. 日志里一出现报错，一分钟内它就来说。
4. 在 Telegram 或飞书里发一张截图给它，它看得懂，也能发文件回来。
5. 扫一次码就能在飞书里和它说话，不用进开发者后台。
6. 电脑关机，它在服务器上照样收消息、跑自动化。

## 步骤和闸门

每一步单独有用、单独提交，可以停在那里。

| 步 | 内容 | 设计 | 前置 | 闸门 |
|---|---|---|---|---|
| 0 | 核对：飞书扫码（要用户扫一次）、Codex 续接时的技能目录 | “没有验证的假设” | 无 | 结果写进设计，不成立的先改设计 |
| 1 | 搜以前的对话，短词的修正（窗口的搜索一起） | BR1 | 无 | BOTSEARCH：两个字的中文词搜得到；低一档的搜不到主人的对话 |
| 2 | 技能：比对、等确认、撤销、设置里的一节 | BR2 | 0 的 Codex 那项 | BOTSKILL；真实 Claude、Codex 各一次：一个会话写，新会话用上 |
| 3a | `watch` | BR3 | 无 | BOTWATCHCMD：一秒 1 万行时内存不涨、只醒一次；关掉后进程组没了 |
| 3b | `hook` | BR3 | 3a 的合并 | BOTHOOK；请求解析 fuzz 60 秒无崩溃；带 `Origin` 的被拒 |
| 4 | 文件收发，Telegram；ybase 的流式上传 | BR4 | 无 | BOTFILES：陌生人发的不下载；低一档发不出 `outbox/` 以外的；ybase 的 `tools/check.sh` 通过，Windows 在 102windev 上传一次 |
| 5a | 飞书：帧、连接、收发文字、扫码、手动填 | BR5 | 0 的飞书那项 | BOTFS；帧和登记的 fuzz 各 60 秒；真实飞书收发，断网重连 |
| 5b | 飞书：卡片按钮、Markdown、文件 | BR5 | 4、5a | BOTFS 的按钮和文件；真实飞书点一次批准 |
| 6a | 常驻的理由、`ycoded service`、登录失效的通知 | BR6 | 3a、3b | OrbStack 虚拟机：只开 Telegram、没有自动化，30 分钟后仍收得到；重启机器后仍收得到 |
| 6b | 新建时选住在哪、搬家 | BR6 | 2、6a | BOTMOVE；导入的 fuzz 60 秒；搬完两边不会同时回话 |
| 7 | 看一看 | BR7 | 1 | BOTLOOK：材料没变不起会话；真实 Claude 一次，确认它改不了文件 |
| 8 | 收尾：`docs/bots.md`、`docs/remote.md`、`docs/testing.md`；手机的“要学的技能”；全量 `tests/run.sh`、`tools/fuzz.sh replay`、`tools/check-cross.sh`、`tests/bench.sh` 默认项 | BR8、BR10 | 1–7 | 全部通过 |

```
0 ─┬─► 2 ───────────────┐
   └─► 5a ──► 5b        ├─► 6b ─┐
1 ──► 7       ▲         │       ├─► 8
3a ─► 3b ─► 6a ─────────┘       │
4 ────────────┘─────────────────┘
```

按 1、2、3、4、5、6、7 的顺序做。

## 顺序的理由

- 搜索和技能在前：不依赖外部平台，后面每个渠道、每台机器上的 bot 都用得上。
- 文件在飞书前：接口先用 Telegram 定下来，飞书只写映射。
- 服务器在触发方式之后：“什么算常驻的理由”要等 `watch`、`hook` 都有了一次写对。
- 看一看放最后：它提的建议，要靠前面的能力才做得成。

## 需要用户动手的

- 第 0 步：用飞书扫一次码。会在你的企业里建一个测试应用，之后可以删。
- 第 5b 步：在飞书里点一次按钮。
- 第 6 步：只用本机的 OrbStack 虚拟机；要上你自己的服务器时先问。

## 和别的批

- **第 28 批（多账号）**：也改 agent 的启动和 `agents.json`。第 2 步只碰技能的加载，冲突小；它的第 4 步开工时错开。
- **第 21 批**：取消那里对飞书的暂停；GitHub 渠道仍暂停。
- **第 9 批（远程）**：第 6 步用它的 `ycoded`、bridge 和环境，不改协议。

## 风险

| 风险 | 怎么办 |
|---|---|
| 别人的话经技能变成长期的指令 | 不是主人的轮次一律等确认，确认时看得到全文 |
| `watch` 写得太宽，一直叫醒 | 30 秒间隔、每小时 20 次、每次运行的上限 |
| 飞书的企业不许扫码建应用 | 手动填的表单 |
| 服务器上的 bot 是完全访问，没人看着 | 上限照旧；搬过去的自动化默认关；安装时写明 |
| `AGENTS.md` 超过 6 KB | 单元测试断言，缩短旧的 |

## 不做的

见设计的“不做的”。

## 进度

| 步 | 状态 |
|---|---|
| 0 | Codex 那项成立（12-25）；飞书那项等用户扫码 |
| 1 | 做完（12-25）：`search_threads`、短词；单元测试、BOTSEARCH 过；真实 Claude、Codex 都用它找到了旧对话 |
| 2 | 做完（12-25）：BOTSKILL、`fuzz_skillmd` 过；BOTLEARN 用真实 Claude（haiku）、Codex（gpt-6-luna）过。顺带修了两处：Claude 的 bot 会话一直没拿到 `AGENTS.md`；技能多时 Codex 不知道学会的技能什么时候用。手机应用没编译 |
| 3a | 做完（12-25）：`watch`；单元测试、`fuzz_wakebuf`、BOTTAIL 过；手机应用没编译 |
| 3b | 做完（12-25）：`hook`；和设计不同：地址存在单独的文件里，命令读文件；单元测试、`fuzz_http`、BOTHOOK 过。真实 Claude（haiku）：盯日志选了 `watch`，提交后通知选了 `hook` 并写好了 post-commit；“在后台跑完告诉我”用的是它自己的后台任务。手机应用没编译 |
| 4 | 做完（12-25）：Telegram 收发文件、ybase 0.7.0 的 `from_file`；单元测试、`fuzz_telegram`、`fuzz_channel`、BOTFILES、BOTTG、BOTCHAN 过；102windev 上 `net`、`telegram`、`channels`、`store` 354 项过。没用真的 Telegram 机器人试；手机应用没编译 |
| 5a | 代码和测试做完（12-25）：ybase 0.8.1（写 protobuf、WebSocket 结束就停定时器）；单元测试、`fuzz_feishu` 60 秒、BOTFS（也用独立的 core 进程）、BOTTG、BOTCHAN、BOTFILES、交叉检查过。顺带修了：渠道的定时器让 core 退不出去；没连上时的答复要等下一轮才发。**没用真的飞书试**：等用户扫一次码；102windev 上 `feishu`、`net`、`telegram`、`channels`、`store` 450 项过，窗口没在 Windows 上看；手机应用没编译 |
| 5b | 代码和测试做完（12-25）：答复成卡片、问题的按钮、文件两个方向；单元测试、`fuzz_feishu` 60 秒、BOTFSCARD、BOTFS、BOTTG、BOTCHAN、BOTFILES、交叉检查过。渠道的自测拆到 `bottests_chan.c`。**没用真的飞书试**，和 5a 一起等用户扫码 |
| 6a | 做完（12-25）：渠道留住 core、`ycoded service`、换构建时让位、登录失效告诉主人；单元测试、`fuzz_logintext` 60 秒、交叉检查、`tools/orb-bot.sh`（真的 systemd，含整机重启）过。没试过：安装时没开 linger 的用户、macOS 上的 `service` |
| 6b | 做完（12-25）：BOTMOVE（假的 ssh，搬过去再搬回来，也在 900×600 看过）、`test_botpack`、`fuzz_botpack` 60 秒过。顺带修了两处：切到另一台电脑后，编号相同的 bot 会显示这台电脑的旧数据；bot 页打开面板时输入框会被切掉。没在真的服务器上搬过 |
| 7 | 做完（12-25）：`look.c`、schema 47；单元测试、`fuzz_look` 60 秒、BOTLOOK、交叉检查过；BOTLOOKREAL 用真实 Claude、Codex 各一次，都没写文件。定时那一路只在单元测试里按时间验过，没有真等过 4 小时 |
| 8 | 做完（12-25）：全量 `tests/run.sh` 608 过、0 败、2 跳过（远程桌面的两项，这棵工作树旁边没有 yremote-lab）；`fuzz.sh replay`、`check-cross.sh` 过；`bench.sh` 默认项除体积外都在预算内：app 12.9 MB，预算 12（12-24 的 master 已经 12.55 MB），要不要提高由用户定；iOS（模拟器）和 Android（调试版）都编译通过，没在手机上跑。**还等用户**：飞书扫一次码、点一次卡片按钮 |
