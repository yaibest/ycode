# agent 目录、账号、供应商、登录

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## agent 目录

- agent 目录在 `agents.c`：内置条目加上数据目录里的 `agents.json`，可指定 `driver`。**每个 CLI 只列一次**（2026-11-29）：有原生驱动的（Claude Code、Codex）不再列它们的 ACP 适配器，Gemini 去掉，加了 Antigravity（`agy acp`）；内置条目在 `agents.json` 里可以有一条只带 id 的覆盖（`enabled: false` 关掉、`args` 接在它自己的参数后面、`env`，`agents.c` 的 `override`），关掉的不可用、哪里都不出现；设置的 Agent 页每行一个开关、一个设置按钮（原生的两个没有，它们的配置在“账号与供应商”页），“添加 Agent…”加自定义的（名字、协议、命令、参数、变量，`CMD_AGENT_ACCOUNT` 的 i1 为 3，`accounts.c` 的 `yc_agent_entry_save`；恢复默认就删掉覆盖）。**自定义 CLI 地址**（2026-12-08）：协议选 ACP、Claude Code 或 Codex（写进条目的 `driver`），后两种走原生驱动，用来跑不在 PATH 上的、别的版本的 Claude Code / Codex；命令可以是 PATH 上的名字或完整路径（`~/` 展开成主目录，旁边“选择…”开系统的文件对话框），选 Codex 时参数填上 `app-server`（它的驱动和 app-server 说话）；没写 `brand` 的按协议用 Claude Code / Codex 的标志；这类条目不进账号页的卡片（卡片只收内置的和带 `home` 的），在 Agent 页“你添加的”里有自己的设置按钮。它没有 `home` 时和内置的共用同一个配置目录，所以续接身份相同，同会话换过去不用交接；名字里有 KEY、TOKEN、SECRET、PASSWORD、AUTH 的变量窗口只拿到提示（`yc_env_name_secret`），原样存回提示时保留原值。自测 AGENTS。

## 档案：多账号、多供应商

- **多账号、多供应商是“档案”**（`research/ycode-多账号与多供应商设计.html`，2026-11-29，每个档案是一份独立的 agent 实例，不做协议代理）：`agents.json` 里带 `base` 的条目继承那个 agent 的命令、参数、驱动、标志，另给 `home`（账号是用户自己在那里登录的；怎么交给 CLI、要去掉登录 shell 的哪些变量、会话目录在哪，都在 `agent/isolate.c` 的表里，每个 CLI 一行：Claude 是 `CLAUDE_CONFIG_DIR`，Codex 是 `CODEX_HOME`。一个 agent 用哪一行，看条目里的 `cli`，没写就看驱动、程序名、它的 `base`）、`env`（值里的 `${名字}` 启动时取自登录 shell 的环境，密钥不进 ycode 的数据库、日志和消息；缺了这个档案不可用，`RK_AGENTS` 的 `missing`）、`models`（替换 agent 报的模型选项，`yc_agent_config_models`）。启动环境一律经 `yc_agent_env`：去掉宿主 Claude Code 会话的变量（`CLAUDECODE` 等），有自己路由的档案再去掉同一家的（`ANTHROPIC_*`、`OPENAI_*`……）。

## 续接身份和换档案

- **续接身份**（`yc_agent_continuation`）是驱动加 CLI 存会话的目录的真实路径；同会话换档案（`core.c` 的 `switch_agent`）：身份相同就带着原会话 id 重启（不交接、能回退），回到停泊过的身份就续接它的会话、只交接离开期间的条目（`handoff_from`），否则全量交接；离开的会话存在 threads 行的 `parked`（schema 9，最多 8 个）；交接在带着它的那一轮无错结束后才清掉。模型菜单在当前 agent 的模型之后列出其他 agent 的（`composer.c` 的 `other_of`，菜单开着时订阅它们的 `RK_AGENTOPTS`），选一个就是 `CMD_SET_AGENT` 带模型（s2）。设置的 Agent › 账号与供应商（`SET_PAGE_ACCOUNTS`，`views/providerview.c` 的 `ui_accounts_page`：每个供应商一张卡片，Claude Code、Codex 的订阅各一张（CLI 自己的登录和加的账号），API 按 `provider`（保存时记下的预设名）、否则按 URL 认出的预设、否则按主机名分组，卡片头的 ＋ 在这个供应商下再加一个）有“添加账号”（`CMD_AGENT_ACCOUNT`，`core/agent/accounts.c`：写 `agents.json`、建目录、把会话目录链接到来源 agent 的，换账号不用交接）。自测 PROFILES（`run.sh` 里单独的数据目录）。
- **换过账号的会话**（第 28 批，2026-12-25，设计 `docs/design/agent/accounts.md` AC1）：Claude Code 从 2.1.341 起逐步开始拦“另一个账号的会话”。用户在 YCode 里换过账号的会话记 `threads.account_ok`（schema 44），续接时带 `CLAUDE_CODE_DISABLE_ACCOUNT_DIALOG=1`（用变量不用 `--allow-account-switch`：旧版本遇到不认识的参数会退出）。没换过却被拦的（CLI 的话里有 `--allow-account-switch`）：`yc_ev_account_stop` 结束这一轮、留着会话、什么都不发，错误条目的 `title` 是 `account-stop`，下面有“用现在的账号继续”（`CMD_CONTINUE`：记下同意，把那条消息再发一次）。以前这种情况会被当成会话丢了，把整段对话交给新账号的新会话。
- **账号读全局说明**（同上，AC2，`agent/isolate.c`）：设了 `CLAUDE_CONFIG_DIR` 以后 Claude Code 不再读 `~/.claude/CLAUDE.md` 和 `rules`（2.1.355 上确认过）。加账号时默认写一个 `@~/.claude/CLAUDE.md`、把 `rules` 链过去；文件夹里已有的一律不动。没读的账号在它那一行下面说明，点“也读它们”才加（`CMD_AGENT_ACCOUNT` i1 4）；`RK_AGENTS` 的 `no_instructions` 在线程池上看文件算出来。

## agy 的账号（第 28 批，2026-12-25）

- **怎么分开**：会话的命令行带 `--gemini-dir=<账号>/.gemini`，环境带 `AGY_CLI_FORCE_FILE_TOKEN_STORAGE=1`（没有它，登录在钥匙串里，不跟目录走）；登录和查额度的命令不认那个参数，改用 `HOME=<账号>`，只给这些命令用，会话的 `HOME` 不变（git、ssh 要用户自己的配置）。`GEMINI_API_KEY` 这类会指向别的账号的变量去掉。命令由 `yc_agent_command` 拼：程序和它自己的参数，去掉从 `acp` 开始的那一段。
- **先确认，再使用**（`agent/isocheck.c`，AC4）：那个变量没有写进 agy 的文档，所以每次 core 启动后第一次用 agy 的账号前，在 `<数据目录>/isocheck` 这个空文件夹里试两样：`acp` 开会话要回答“需要登录”，`login --status` 要说没登录。程序换了（真实路径、大小、修改时间）就再试。空文件夹里已经登录，说明没有分开：账号不加、会话不启动、状态和额度不查、也不登录，原因照实写；默认登录照常能用。真实的 agy 1.6.4 上试一次约 1–3 秒，等着它的消息、登录和额度随后自己继续（`yc_isocheck_hold`）。`yc_agent_env` 和 `yc_agent_command_env` 最后把关：没有确认过的不给环境，所以漏掉等待的地方也启动不了。
- **登录**：`agy login --no-browser`，链接和粘贴验证码的输入框显示在账号那一行下面；状态用 `agy login --status`。两条都是文字，由 `agent/logintext.c` 读（`fuzz_logintext`）。YAgent 的 `ya_rpc` 对没有 `on_message` 的子进程不按 JSON 行读，登录链接和邮箱因此不进日志。
- **没有退出按钮**：没有试过 `agy logout` 在账号的 `HOME` 下会不会连钥匙串里的默认登录一起清掉。要退出，在终端里用“复制登录命令”那一行的变量跑 `agy logout`，或者删掉账号和它的文件夹。
- 会话不共用：换到另一个账号按换 agent 处理，带交接。额度用 `agy usage --json`（没登录时立刻退出；`-p /usage` 会自己开始登录并等 60 秒）。用量统计也扫每个账号的 `.gemini/antigravity*/conversations`。
- 自测 ACCOUNTS（`tests/mock_agy.py`：登录按文件夹区分；数据目录里有 `mock-agy-leaks` 时变量不起作用）和 QUOTACLI 的第二个账号。真实的 CLI 手动跑：`YCODE_SELFTEST_ACCOUNTS=1 YCODE_ACCOUNTS_OF=antigravity`，加账号、拿到登录链接后取消、发一条消息看它说要登录；不登录，不花额度（12-25 在 1.6.4 上跑过）。

## 供应商

- **供应商**（设计第 7 节）：带 `url`、`key` 的档案，Claude Code 经 `ANTHROPIC_BASE_URL` / `ANTHROPIC_AUTH_TOKEN`（别名 `ANTHROPIC_DEFAULT_*_MODEL` 都指向它的第一个模型），Codex 经命令行上的 `-c model_providers.ycode.*`（`yc_agent_codex_args`，`wire` 选 responses / chat，模型在 `thread/start` 里给）；起始模型是这个线程上次的，否则第一个（`yc_agent_start_model`）。那一页的“添加供应商”对话框（`views/providerview.c`：选 CLI、预设（常见供应商的端点）或自定义 / 中转、URL、key、拉取模型列表后勾选、按 id 添加），保存是 `CMD_AGENT_ACCOUNT` 的 i1 为 2（key 留空保留原来的）；拉列表是 `CMD_PROVIDER_MODELS` / `EV_PROVIDER_MODELS`（`core/agent/providers.c`：NET 车道的任务经 core/net 请求（`yc_api_get` / `yc_api_req`，`docs/network.md`），key 只在请求头里，不进命令行和文件；启动时仍清理旧版本留下的 `curl-*.cfg`；`modellist.c` 猜列表地址、解析各家的形状，`fuzz_models`）。自测 PROVIDERS（`tests/mock_api.py` 是假的模型列表 API）。

## 模型的思考等级和上限（models.dev）

- **为什么需要**（2026-12-04 实测，codex-cli 0.172.0）：`model/list` 不管 `-c model_provider` 是什么都只回 OpenAI 自己的 11 个模型；`thread/start` 接受任意模型 id，但 `reasoningEffort` 是 null，并警告 “Model metadata for `x` not found. Defaulting to fallback metadata”。`turn/start` 不做客户端校验（`deepseek-v4-pro` + `xhigh`、+ 不存在的等级都发得出去）。所以第三方模型的思考等级和上下文窗口 agent 自己不知道，ycode 以前也就没有等级可选（`drv/codex.c` 的 `emit_config` 里当前模型不在列表中就一个选项都不发）。
- **数据来源**：`https://models.dev/api.json`（MIT，`anomalyco/models.dev`；默认不含图像 / 语音这类专用模型，`?type=all` 才有）。形状：`{providerId: {id, name, api, env, npm, doc, models: {modelId: {id, name, reasoning, reasoning_options, limit:{context,input,output}, canonical_model_id, status, …}}}}`；`reasoning_options` 的元素是 `{type:"effort", values:[…]}`、`{type:"toggle"}` 或 `{type:"budget_tokens", min, max}`，等级名是 none / minimal / low / medium / high / xhigh / max，和 `yc_effort_name` 一一对应。**同一个模型在不同供应商下不一样**（`deepseek-v4-pro` 的 `limit.output` 见过 65536 / 384000 / 393216），所以只按（供应商，模型）查，绝不按 canonical id 全局查。
- **缓存和抓取**（`third_party/yagent/src/model/modelmeta.c` 纯解析 / 查表 / 缓存文件，`core/agent/modelmeta_state.c` 状态和抓取）：`<data dir>/cache/models.dev.json` 加旁边的 `models.dev.meta`（`fetched_at`），写都是临时文件再改名（`yb_fs_write_atomic`）；启动时在 IO 车道读缓存，没有或超过 7 天才在 NET 车道用 `yc_api_get` 抓（公开文件、不要 key），抓失败保留旧表继续用；新增 / 修改供应商时（`accounts.c` 的 `yc_agent_provider_save`）再抓一次。不是每次启动都打网络，也没有条件请求（没有 ETag / If-None-Match）。
- **上限和计数**：文件最多读 8 MB（`YA_META_FILE_MAX`，超过就当没有，等下一次抓取替换）；表里最多 512 个供应商、6000 个模型、每个模型 8 个等级，id ≤ 96 字节、名字 ≤ 64、URL ≤ 200；超出、id 放不下、同一供应商里 id 重复的模型都不保留，记在 `dropped_providers` / `dropped_models`（`yc_meta_stats_get` 能看到，`test_modelmeta` 断言）。内存里只留用到的字段。表由 `ya_meta_ref` / `yc_meta_unref` 计数，换表时还在用的旧表等最后一个使用者放手才释放。
- **认供应商和模型**（不猜）：档案的 `url` 和 models.dev 的 `api` 相同（末尾斜杠、大小写不计）→ 同一主机且只有一个 → 档案的 `provider`（预设名）和供应商的 `name` 或 `id` 相同；两个都符合或都不符合就是“不认识”，按未知显示。模型：id 相同 → `canonical_model_id` 相同 → 最后一个 `/` 之后的段相同且只有一个（OpenRouter 式的 `vendor/model` 对上纯 id，或反过来）；多于一个就不认。
- **用在哪**（信任顺序：agent 上报 > models.dev > 写死的兜底，从不覆盖 agent 报的值）：
  - 思考等级：档案的模型 agent 自己列表里没有时，`yc_agent_config_models` 把 agent 报的 `thought_level` 和 `_speed`（那是另一个模型的）去掉，换成 models.dev 的等级（`yc_meta_thought_option`，选项里带 `"source":"models.dev"`）；草稿（还没有会话报告）由 `yc_agent_models_option` 给。toggle 和 budget_tokens 的模型不给等级菜单，`yc_meta_levels_why` 有原因文案（**界面还没显示**，见下面的缺口）。
  - 上下文窗口：`drv/codex.c` 的 272000、`drv/claude.c` 的 200000 之前先问 `yc_meta_window`。
  - 输出上限：`limit.output` 解析了，但 ycode 没有下发 max output token 的通道，**只留作以后展示用**，没有假装能控制。
- **没接的：Codex 的 model catalog**。`ya_meta_codex_catalog` 能按 models.dev 生成 `-c model_catalog_json` 的文本（字段按 0.172 实测），但**没有默认启用**：实测 catalog 是“替换”语义（`model/list` 只剩声明的模型，内置 11 个全没了），而且每个条目必须给 `base_instructions` 或 `model_messages.instructions_template`（不给就报错 `is missing both …`），给空串能过，但那样 Codex 就不带它自己的系统提示了，行为会变差。等级现在由 ycode 自己从 models.dev 给，`turn/start` 照发（实测不校验），所以不需要 catalog。
- **wire_api = "chat" 的 bug**（实测 0.172）：codex 启动时直接退出，报 `` `wire_api = "chat"` is no longer supported``（`agents.c` 的 `yc_agent_codex_args` 还在按档案的 `wire` 写它，`providerview.c` 对 `chat_only` 的预设也强制 chat）。现在 `drv/codex.c` 的 `on_agent_exit` 认出这条报错，在 agent 退出的消息前面加一句 ycode 的说明（`core-codex-wire-chat`：去设置里把协议改成 Responses，或改用 Claude Code）。
- **风险**：上游字段会漂（`reasoning_options` 是新字段，不认识的 `type` 直接忽略；`limit` 为 0 视为没说；超过 1e8 的上限不信）；离线时只有旧缓存或什么都没有（等级菜单就不出现，如实如此）；codex 版本会漂（`drv/codex.c` 顶部写的是按 0.159.2 校验的 schema，catalog 的字段是 0.172 实测的）；models.dev 是社区维护的，价格和上限都可能滞后于厂商。
- **测试**：`tests/unit/test_modelmeta.c`（形状、识别规则、边界、缓存文件、catalog）、`tests/fuzz/fuzz_modelmeta.c`（任意字节进；种子在 `tests/fuzz/corpus/modelmeta/`）。fuzz 抓到过三处：同一供应商里重复的 id（查表有歧义 → 解析时去重并计数）、`put()` 允许长度等于缓冲区大小（多写 1 字节）、放不下 id 的供应商被留成空 id（现在整个不保留并计数）。

## 在窗口里登录 CLI

- **在窗口里登录 CLI**（设计第 8 节，`core/agent/login.c`，`CMD_AGENT_AUTH` / `EV_AGENT_AUTH`，后者发给所有窗口）：订阅卡片的每个账号（CLI 自己的和加的文件夹）显示登录状态、登录 / 退出；Claude Code 用它自己的 `claude auth status --json`、`auth login --claudeai|--console|--sso`（作为子进程：它自己打开浏览器，窗口显示它打印的链接和粘贴验证码的输入框，验证码写进它的 stdin；`ya_rpc` 为此有 `on_raw` 和 `ya_rpc_write_raw`）、`auth logout`；Codex 临时起一个 `codex app-server` 用 `account/read`、`account/login/start`（chatgpt 的 `authUrl` 显示成“打开页面 / 复制链接”，由用户自己打开，窗口不自动打开（2026-11-29 自动打开在长地址上循环打开过）；chatgptDeviceCode 显示验证码；apiKey）、`account/login/completed`、`account/logout`；登录超过 15 分钟没完成就结束。页面回不到本机时的“回调码”：Claude 的验证码输入框在整个登录期间都在（不依赖认出它的提示），写进它的 stdin；Codex 的 app-server 没有输入验证码的接口，它的 ChatGPT 登录等浏览器跳到它自己在本机开的 `http://localhost:1455/auth/callback?code=…`，跳不过来时把浏览器停留的地址粘贴进来，core 在 NET 车道经 core/net 在本机请求它（只认 localhost / 127.0.0.1 / [::1] 且带 code 的地址），等于替浏览器完成那次跳转。自测 LOGINS（mock_claude 的 `auth` 子命令、mock_codex 的 `account/*`）。

## 对话框的尺寸

- **对话框不超过窗口**：`kit_dialog` 的内容在一个滚动区里（高度取上一帧量出的内容和窗口剩下的空间里较小的），底部按钮在滚动区外总看得见；多数据的列表只构建看得见的行（供应商对话框的模型列表）。供应商对话框的大小固定（宽度取窗口、正文高度在 380–560 之间取窗口剩下的），不随模型多少、搜索、“已选”切换而变：宽窗口左边是表单（预设用 kit 的 `kit_select_field`：带边框的选择框，和输入框一样高），右边是填满高度的模型面板（标题和全选 / 清空 / 获取、搜索和“全部 N / 已选 M”切换、列表、底部按 id 添加）；窄窗口里“连接 / 模型”两个标签页，各占同样的高度，不嵌套滚动。

## 仅直连的端点（2026-12-12，api-client.md AP3）

供应商对话框“运行于”多了第三项“仅直连”：选它时多一个“协议”（Chat Completions / Anthropic Messages），URL 按协议取预设的那一种，保存成 `{"id", "name", "api": "chat" | "messages", "url", "key", "models", "allow_lan_http"}`，没有 `base`。core 把这类条目放在单独的直连表里（`yc_direct_*`），它们不是 agent：不出现在开会话、角色、bot 的任何选择里，只出现在供应商卡片和文本任务（翻译、写提交信息）的选择里。所有带 URL 的档案（包括这类）都多一个开关“允许局域网里不加密的 http”（`allow_lan_http`，network.md N5），和一个“测试直连”按钮（闪电图标；结果见 `docs/agents.md` 的“直连模型 API”）。删除和别的档案一样（`CMD_AGENT_ACCOUNT` i1 0）。自测 DIRECT（截图 `direct-dialog`、`direct-accounts`）。

