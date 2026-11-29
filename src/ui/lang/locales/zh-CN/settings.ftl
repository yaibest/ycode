## 设置窗口。译名参照 Winc（crates/winc-i18n，Apache-2.0）。

settings-title = 设置
settings-open = 设置…
settings-search-placeholder = 搜索设置
settings-search-results = 搜索结果
settings-search-empty = 没有匹配的设置
settings-reset = 恢复默认
settings-close = 关闭

## 页

settings-page-general = 通用
settings-page-appearance = 外观
settings-page-editor = 编辑器
settings-page-files = 文件
settings-page-agents = Agent
settings-page-accounts = 账号与供应商
settings-page-terminal = 终端
settings-page-git = Git
settings-page-keys = 快捷键
settings-page-about = 关于

## 组

settings-group-language = 语言
settings-group-theme = 主题
settings-group-interface = 界面
settings-group-layout = 布局
settings-group-font = 字体
settings-group-display = 显示
settings-group-opening = 打开
settings-group-agents = Agent
settings-group-diff = 差异
settings-group-keys = 键盘快捷键
settings-group-built-with = 使用的开源组件

## 设置项

settings-language = 界面语言
settings-language-auto = 跟随系统
settings-theme = 模式
settings-theme-light = 浅色
settings-theme-dark = 深色
settings-theme-system = 跟随系统
settings-layout = 窗口布局
settings-layout-desc = IDE：侧栏里是文件、搜索和 Git，会话在标签里。会话页：左边是会话，中间是对话，文件和改动在旁边按需打开的面板里
settings-layout-ide = IDE
settings-layout-thread = 会话页
settings-animations = 动画
settings-animations-desc = 面板、列表和卡片打开、关闭时滑动和淡入淡出
settings-editor-size = 字号
settings-sticky-scroll = 粘滞滚动
settings-sticky-scroll-desc = 滚动时在顶部钉住所在代码块的首行
settings-smooth-caret = 平滑光标移动
settings-smooth-caret-off = 关闭
settings-smooth-caret-snappy = 灵敏
settings-smooth-caret-gliding = 滑行
settings-selection-spaces = 选区中的空白
settings-selection-spaces-desc = 选中的文字中的空格画成圆点
settings-preview-tabs = 预览标签
settings-preview-tabs-desc = 单击文件时在预览标签中打开，打开下一个文件时替换它；双击则保留
settings-terminal-size = 字号
settings-term-place = 会话页里的终端
settings-term-place-desc = 放在对话旁边面板的一个标签里，或者做成从底部弹出的抽屉
settings-term-place-panel = 面板标签
settings-term-place-bottom = 底部
settings-diff-inline = 单栏显示
settings-diff-inline-desc = 文件的改动显示为一栏，而不是左右对照

## Agent

settings-agent-add-title = 添加 ACP Agent
settings-agent-add-desc = 任何在标准输入输出上讲 Agent Client Protocol 的 CLI（ycode 在项目文件夹里启动它）。
settings-agent-edit-builtin = ycode 启动它时额外加上的：跟在它自己的参数后面的参数、它环境里的变量。
settings-agent-edit-custom = 你添加的 ACP agent：启动它的命令、参数和变量。
settings-agent-command = 命令
settings-agent-args = 参数
settings-agent-args-more = 附加参数
settings-agent-env = 环境变量
settings-agent-env-desc = 每行一个 NAME=value。写成 ${"{"}NAME{"}"} 就从你的 shell 里取；密钥保存在 agents.json 里，只有你能读。
settings-agent-reset = 恢复默认
settings-agent-settings = 设置
settings-agent-delete = 移除
settings-agent-off = 已关闭
settings-agent-add = 添加 ACP Agent…
settings-group-custom-agents = 你添加的
settings-agents-native-note = Claude Code 和 Codex 走它们自己的协议（会话、回退、模型），账号和 API 在“账号与供应商”页。
settings-agent-available = 可用
settings-agent-missing = 未找到
settings-agents-scan = 重新查找
settings-agents-none = 目录中没有 Agent
settings-agent-needs = 需要 { $name }
settings-agent-profile = { $base } · { $home }
settings-agent-remove = 从目录中移除（目录文件夹保留）
settings-agent-copy-login = 复制登录命令
settings-agents-add = 添加账号…
settings-agents-providers = 其他供应商的 API（DeepSeek、Kimi、GLM……）在 agents.json 里写成档案，给出端点和密钥变量；密钥写成 ${"{"}NAME{"}"} 就从 shell 环境里取：{ $path }
settings-account-title = 添加账号
settings-account-desc = Claude Code 或 Codex 的另一个登录，放在单独的文件夹里。会话在同一个 CLI 的账号之间切换时接着原来的会话。
settings-account-name = 名字
settings-account-folder = 配置文件夹
settings-account-login = 然后在终端里登录一次：
settings-account-login-claude = 然后在终端里运行一次，并在里面输入 /login：
settings-account-how = 登录方式
settings-account-how-claudeai = 订阅
settings-account-how-console = Console
settings-account-how-sso = SSO
settings-account-how-chatgpt = ChatGPT
settings-account-how-device = 验证码
settings-account-how-apikey = API Key
settings-account-after = 添加后会在浏览器里打开登录页，在那里完成后，这里会显示已登录。
settings-account-after-key = Key 由 Codex 保存在这个账号的文件夹里，ycode 不保存。
settings-account-add = 添加

## 关于

settings-version = 版本 { $version }
settings-version-copied = 已复制版本号
settings-about-tagline = 编程 Agent 的桌面控制台
settings-group-chat = 对话
settings-followup = agent 工作时发送的消息
settings-followup-desc = 排到这一轮之后，或者插进正在进行的这一轮。⌘↵ 用另一种。
settings-followup-queue = 排队
settings-followup-steer = 插话
settings-notify = 通知
settings-notify-desc = 你在看别处时，agent 做完、出错或等你答复，发系统通知
settings-density = 对话里的工具调用
settings-density-desc = 全部显示；只显示失败的（和正在运行的）；或者只显示正在运行的，思考过程也不显示。子 agent 总是显示。
settings-density-all = 全部
settings-density-failed = 失败的
settings-density-none = 不显示
settings-group-agent-tools = 协作
settings-agent-tools = 允许 agent 使用其他会话
settings-agent-tools-desc = ycode 启动的 agent 可以列出和阅读这个项目的会话、为一个任务开新会话（默认在单独的工作树里）并等它做完。每次调用和 agent 的其他工具一样先征得你的同意。agent 下次启动时生效。

## 供应商（views/providerview.c）

settings-group-providers = 供应商
settings-group-accounts = 账号
settings-providers-none = 还没有。供应商让 Claude Code 或 Codex 改用别的 API：DeepSeek、Kimi、GLM、通义千问、OpenRouter，或者你自己的中转。
settings-providers-add = 添加供应商…
settings-provider-edit = 编辑
settings-provider-remove = 移除
settings-provider-models = { $n } 个模型
provider-title-add = 添加供应商
provider-title-edit = 编辑供应商
provider-desc = Claude Code 或 Codex 改用的 API：某家供应商的，或者中转的。密钥保存在 ycode 的 agents.json 里，只有你能读。
provider-cli = 运行在
provider-preset = 预设
provider-preset-custom = 自定义 / 中转
provider-name = 名字
provider-url = Base URL
provider-url-claude = 它的 Anthropic 兼容（Messages）端点
provider-url-codex = 它的 OpenAI 兼容端点
provider-key = API Key
provider-key-keep = 留空则保留原来的（{ $hint }）
provider-wire = API
provider-wire-responses = Responses
provider-wire-chat = Chat Completions
provider-models = 模型
provider-fetch = 获取模型列表
provider-fetching = 正在获取…
provider-fetched = 共 { $n } 个
provider-models-none = 从 API 获取列表，或者点 ＋ 按 id 添加模型。
provider-picked = 已选 { $n } 个
provider-model-id = 模型 id
provider-model-add = 添加
provider-search = 搜索模型
provider-all = 全选
provider-none = 清空
provider-picked-only = 只看已选
provider-filter-all = 全部 { $n }
provider-filter-picked = 已选 { $n }
provider-no-match = 没有匹配的模型。
provider-tab-connection = 连接
provider-tab-models = 模型（{ $n }）
provider-add-title = 添加模型
provider-add-desc = API 没有列出的模型，按 id 添加，添加后即为已选。
provider-model-name = 名字（可选）
provider-model-name-hint = 菜单里显示的名字；留空则显示 id
provider-save = 保存
accounts-claude = Claude Code 订阅
accounts-codex = Codex 订阅
accounts-default = 默认登录
accounts-default-desc = CLI 自己的文件夹
accounts-add-here = 在这个供应商下添加
accounts-add-account-here = 添加账号
accounts-intro = 每个供应商一张卡片：CLI 自己登录的订阅，以及它们用 key 调用的 API。
accounts-checking = 正在检查…
accounts-not-signed-in = 未登录
accounts-waiting = 正在等待登录…
accounts-failed = 未登录：{ $why }
accounts-login = 登录
accounts-logout = 退出登录
accounts-login-claudeai = Claude 订阅
accounts-login-console = Anthropic Console（按 API 计费）
accounts-login-sso = 单点登录（SSO）
accounts-login-chatgpt = ChatGPT
accounts-login-device = ChatGPT（用验证码）
accounts-login-apikey = OpenAI API Key…
accounts-browser-claude = 在打开的浏览器里登录。如果没有打开，就从这里打开页面。
accounts-browser-codex = 打开登录页面，或者复制地址到浏览器里打开，在那里登录。
accounts-device = 打开页面并输入这个验证码：
accounts-open-page = 打开页面
accounts-copy-link = 复制链接
accounts-code = 页面上的验证码
accounts-code-hint = 如果页面没法自己回到 ycode，它会显示一个验证码：粘贴到这里。
accounts-callback-hint = 如果浏览器最后停在一个打不开的页面（localhost:1455…），把它的地址复制过来粘贴到这里。
accounts-callback = 浏览器最后停留的地址
accounts-submit = 提交
accounts-apikey = OpenAI API Key
accounts-api-key-method = API Key
