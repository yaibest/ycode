# agent 目录、账号、供应商、登录

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## agent 目录

- agent 目录在 `agents.c`：内置条目加上数据目录里的 `agents.json`，可指定 `driver`。**每个 CLI 只列一次**（2026-11-29）：有原生驱动的（Claude Code、Codex）不再列它们的 ACP 适配器，Gemini 去掉，加了 Antigravity（`agy acp`）；内置条目在 `agents.json` 里可以有一条只带 id 的覆盖（`enabled: false` 关掉、`args` 接在它自己的参数后面、`env`，`agents.c` 的 `override`），关掉的不可用、哪里都不出现；设置的 Agent 页每行一个开关、一个设置按钮（原生的两个没有，它们的配置在“账号与供应商”页），“添加 ACP Agent…”加自定义的（名字、命令、参数、变量，`CMD_AGENT_ACCOUNT` 的 i1 为 3，`accounts.c` 的 `yc_agent_entry_save`；恢复默认就删掉覆盖）；名字里有 KEY、TOKEN、SECRET、PASSWORD、AUTH 的变量窗口只拿到提示（`yc_env_name_secret`），原样存回提示时保留原值。自测 AGENTS。

## 档案：多账号、多供应商

- **多账号、多供应商是“档案”**（`research/ycode-多账号与多供应商设计.html`，2026-11-29，照 t3code 的 ProviderInstance，不做 Cindy 的协议代理）：`agents.json` 里带 `base` 的条目继承那个 agent 的命令、参数、驱动、标志，另给 `home`（按驱动设 `CLAUDE_CONFIG_DIR` / `CODEX_HOME`，账号是用户自己在那里登录的）、`env`（值里的 `${名字}` 启动时取自登录 shell 的环境，密钥不进 ycode 的数据库、日志和消息；缺了这个档案不可用，`RK_AGENTS` 的 `missing`）、`models`（替换 agent 报的模型选项，`yc_agent_config_models`）。启动环境一律经 `yc_agent_env`：去掉宿主 Claude Code 会话的变量（`CLAUDECODE` 等），有自己路由的档案再去掉同一家的（`ANTHROPIC_*`、`OPENAI_*`……）。

## 续接身份和换档案

- **续接身份**（`yc_agent_continuation`）是驱动加 CLI 存会话的目录的真实路径；同会话换档案（`core.c` 的 `switch_agent`）：身份相同就带着原会话 id 重启（不交接、能回退），回到停泊过的身份就续接它的会话、只交接离开期间的条目（`handoff_from`），否则全量交接；离开的会话存在 threads 行的 `parked`（schema 9，最多 8 个）；交接在带着它的那一轮无错结束后才清掉。模型菜单在当前 agent 的模型之后列出其他 agent 的（`composer.c` 的 `other_of`，菜单开着时订阅它们的 `RK_AGENTOPTS`），选一个就是 `CMD_SET_AGENT` 带模型（s2）。设置的 Agent › 账号与供应商（`SET_PAGE_ACCOUNTS`，`views/providerview.c` 的 `ui_accounts_page`：每个供应商一张卡片，Claude Code、Codex 的订阅各一张（CLI 自己的登录和加的账号），API 按 `provider`（保存时记下的预设名）、否则按 URL 认出的预设、否则按主机名分组，卡片头的 ＋ 在这个供应商下再加一个）有“添加账号”（`CMD_AGENT_ACCOUNT`，`core/agent/accounts.c`：写 `agents.json`、建目录、把会话目录链接到来源 agent 的，换账号不用交接）。自测 PROFILES（`run.sh` 里单独的数据目录）。

## 供应商

- **供应商**（设计第 7 节）：带 `url`、`key` 的档案，Claude Code 经 `ANTHROPIC_BASE_URL` / `ANTHROPIC_AUTH_TOKEN`（别名 `ANTHROPIC_DEFAULT_*_MODEL` 都指向它的第一个模型），Codex 经命令行上的 `-c model_providers.ycode.*`（`yc_agent_codex_args`，`wire` 选 responses / chat，模型在 `thread/start` 里给）；起始模型是这个线程上次的，否则第一个（`yc_agent_start_model`）。那一页的“添加供应商”对话框（`views/providerview.c`：选 CLI、预设（端点取自 Cindy 的模型注册表）或自定义 / 中转、URL、key、拉取模型列表后勾选、按 id 添加），保存是 `CMD_AGENT_ACCOUNT` 的 i1 为 2（key 留空保留原来的）；拉列表是 `CMD_PROVIDER_MODELS` / `EV_PROVIDER_MODELS`（`core/agent/providers.c`：NET 车道跑 `curl -K`，URL 和鉴权头写在数据目录 0600 的临时配置文件里，用完即删，启动时清残留；`modellist.c` 猜列表地址、解析各家的形状，`fuzz_models`）。自测 PROVIDERS（`tests/mock_api.py` 是假的模型列表 API）。

## 在窗口里登录 CLI

- **在窗口里登录 CLI**（设计第 8 节，`core/agent/login.c`，`CMD_AGENT_AUTH` / `EV_AGENT_AUTH`，后者发给所有窗口）：订阅卡片的每个账号（CLI 自己的和加的文件夹）显示登录状态、登录 / 退出；Claude Code 用它自己的 `claude auth status --json`、`auth login --claudeai|--console|--sso`（作为子进程：它自己打开浏览器，窗口显示它打印的链接和粘贴验证码的输入框，验证码写进它的 stdin；`yc_rpc` 为此有 `on_raw` 和 `yc_rpc_write_raw`）、`auth logout`；Codex 临时起一个 `codex app-server` 用 `account/read`、`account/login/start`（chatgpt 的 `authUrl` 显示成“打开页面 / 复制链接”，由用户自己打开，窗口不自动打开（2026-11-29 自动打开在长地址上循环打开过）；chatgptDeviceCode 显示验证码；apiKey）、`account/login/completed`、`account/logout`；登录超过 15 分钟没完成就结束。页面回不到本机时的“回调码”：Claude 的验证码输入框在整个登录期间都在（不依赖认出它的提示），写进它的 stdin；Codex 的 app-server 没有输入验证码的接口，它的 ChatGPT 登录等浏览器跳到它自己在本机开的 `http://localhost:1455/auth/callback?code=…`，跳不过来时把浏览器停留的地址粘贴进来，core 在 NET 车道用 curl 在本机请求它（只认 localhost / 127.0.0.1 / [::1] 且带 code 的地址），等于替浏览器完成那次跳转。自测 LOGINS（mock_claude 的 `auth` 子命令、mock_codex 的 `account/*`）。

## 对话框的尺寸

- **对话框不超过窗口**：`kit_dialog` 的内容在一个滚动区里（高度取上一帧量出的内容和窗口剩下的空间里较小的），底部按钮在滚动区外总看得见；多数据的列表只构建看得见的行（供应商对话框的模型列表）。供应商对话框的大小固定（宽度取窗口、正文高度在 380–560 之间取窗口剩下的），不随模型多少、搜索、“已选”切换而变：宽窗口左边是表单（预设用 kit 的 `kit_select_field`：带边框的选择框，和输入框一样高），右边是填满高度的模型面板（标题和全选 / 清空 / 获取、搜索和“全部 N / 已选 M”切换、列表、底部按 id 添加）；窄窗口里“连接 / 模型”两个标签页，各占同样的高度，不嵌套滚动。
