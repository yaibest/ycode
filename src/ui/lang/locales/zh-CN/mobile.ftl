## 手机应用自己的文字（第 17 批；tools/gen-mobile-strings.py 生成，桌面的 tools/gen-i18n.py 不读这个文件）。

## 标签和列表
mobile-tab-home = 总控
mobile-tab-threads = 会话
mobile-tab-projects = 项目
mobile-tab-settings = 设置
mobile-group-waiting = 等你
mobile-group-error = 出错
mobile-group-running = 运行中
mobile-group-review = 待验收
mobile-stat-projects = 项目
mobile-stat-threads = 会话
mobile-stat-running = 运行中
mobile-stat-agents = Agent
mobile-project-all = 全部 { $n } 个会话
mobile-home-unlinked-title = 还没连上电脑
mobile-home-unlinked = 连上以后，这里会列出电脑上的会话。
mobile-home-empty-title = 还没有会话
mobile-computer-add = 添加电脑
mobile-close = 关闭
mobile-search-threads = 搜索会话
mobile-search-projects = 搜索项目
mobile-search-files = 搜索文件
mobile-empty-threads = 还没有会话。点撰写按钮开一个。
mobile-empty-projects = 这台电脑上还没有项目。
mobile-not-connected = 没有连接
mobile-connect-first = 先在设置里连上一台电脑。
mobile-more = 还有 { $n } 个

## 状态
mobile-status-waiting = 等你
mobile-status-running = 运行中
mobile-status-error = 出错
mobile-status-review = 待验收
mobile-running-for = 运行中 { $t }
mobile-ago-now = 刚刚
mobile-ago-min = { $n } 分钟前
mobile-ago-hour = { $n } 小时前
mobile-ago-day = { $n } 天前

## 滑动和菜单
mobile-allow = 允许
mobile-deny = 拒绝
mobile-allow-once = 允许一次
mobile-allow-always = 总是允许
mobile-pin = 置顶
mobile-unpin = 取消置顶
mobile-snooze = 稍后提醒
mobile-archive = 归档
mobile-unarchive = 取消归档
mobile-unsnooze = 放回列表
mobile-group-archived = 已归档
mobile-group-later = 稍后处理
mobile-group-empty = 这里没有会话
mobile-sub-waiting = 主会话在等你答复
mobile-sub-waiting-go = 去答复
mobile-cmd-model = 选择模型
mobile-cmd-effort = 选择思考强度
mobile-cmd-rename = 重命名这个会话
mobile-cmd-clear = 新建会话
mobile-rename = 重命名
mobile-stop = 停止
mobile-new-in-project = 在 { $p } 新建
mobile-changes = 改动
mobile-changes-n = { $n } 个文件
mobile-files = 文件
mobile-terminal = 终端
mobile-terminals-running = { $n } 个在跑
mobile-switcher = 切换
mobile-switch-all-waiting = 等你和运行中 · 所有项目
mobile-switch-project-threads = { $p } 的会话

## 对话
mobile-reply = 回复…
mobile-new-thread = 新会话
mobile-new-thread-in = 新会话 · { $p }
mobile-draft-note = 在 { $p } 里开一个新会话。发出第一条消息时才真的建出来。
mobile-worktree = 工作树
mobile-worktree-off = 工作树 关
mobile-needs-approval = 需要你批准 · { $tool }
mobile-agent = Agent
mobile-model = 模型
mobile-thinking = 思考
mobile-permission = 权限
mobile-switch-agent-note = 换 agent 会接着这个会话
mobile-tool-running = 运行中
mobile-attach-photo = 相册
mobile-attach-camera = 相机
mobile-attach-file = 文件（@）

## 改动、文件、终端
mobile-this-turn = 这一轮
mobile-working-tree = 工作区
mobile-no-changes = 没有改动。
mobile-quote-in-chat = 在对话里引用
mobile-preview = 预览
mobile-copy-path = 复制路径
mobile-truncated = 只显示了一部分：文件更长。
mobile-binary = 这个文件不是文本。
mobile-large = 这个文件太大，不能预览。
mobile-term-new = 新开
mobile-term-ended = shell 已结束（{ $n }）。
mobile-loading-failed = 取不到：{ $why }

## 设置和环境
mobile-computers = 电脑
mobile-connected = 已连接
mobile-connecting = 正在连接…
mobile-disconnected = 没有连接
mobile-pair = 配对一台电脑
mobile-pair-scan = 扫二维码
mobile-pair-paste = 粘贴配对链接
mobile-pair-hint = 在电脑上：设置 › 设备与远程 › 分享码
mobile-add-direct = 按地址添加
mobile-host = 主机
mobile-port = 端口
mobile-key = 直连密钥
mobile-name = 名字
mobile-add = 添加
mobile-cancel = 取消
mobile-done = 完成
mobile-remove = 删除
mobile-platform-import = 导入平台
mobile-appearance = 外观
mobile-theme-system = 跟随系统
mobile-theme-dark = 深色
mobile-theme-light = 浅色
mobile-language = 语言
mobile-about = 关于
mobile-licenses = 开源许可证
mobile-scan-no-camera = 这里用不了相机。改用粘贴配对链接。
mobile-scan-hint = 把相机对准电脑上的二维码。
mobile-version = 版本 { $v }
mobile-link-connecting = 正在连接 { $name }…
mobile-link-down = 没有连上 { $name } · { $why }
mobile-link-none = 没有连接电脑

## 系统的权限提示（Info.plist，生成 InfoPlist.strings）
mobile-plist-local-network = YCode 要在这个网络上连接你的电脑。
mobile-plist-camera = YCode 用相机扫电脑上显示的配对二维码。
mobile-plist-photos = YCode 把你选的图片附到消息里。

## C 库自己的 id（client/*.c）
ycc-cmd-bad = 命令读不出来。
ycc-cmd-field = 命令缺了东西。
ycc-cmd-unknown = 不认识的命令。
ycc-cmd-too-long = 命令太长。
ycc-not-connected = 没有连上电脑。
ycc-env-unknown = 列表里没有这台电脑。
ycc-env-route-bad = 这个地址用不了。
ycc-env-platform-unknown = 先导入这台电脑所在的平台。
ycc-env-too-many = 电脑太多了。
ycc-env-name-empty = 要有个名字。
ycc-env-identity-changed = 这台电脑不是之前配对的那台，已断开。
ycc-platform-bad = 这不是平台的配置。
ycc-platform-too-many = 平台太多了。
ycc-platform-in-use = 还有电脑在用这个平台。
ycc-platform-unknown = 列表里没有这个平台。
ycc-pair-link-bad = 这不是配对链接。
ycc-pair-platform-mismatch = 那个地址上的平台不是这个链接所在的平台。
ycc-pair-platform-unknown = 先导入这个链接所在的平台。
ycc-store-unwritable = 电脑列表保存不了。
ycc-link-start = 连接没能开始。
ycc-term-too-many = 开着的终端太多了。
ycc-thread-unknown = 这个会话已经没了。
ycc-view-unknown = 没有可显示的。
ycc-view-unwritable = 没有可显示的。
res-too-many = 同时打开的太多了。

## 会话页（v4：research/ycode-手机端会话页v4.html）
mobile-ask-kind = 请求权限
mobile-ask-more = 还有 { $n } 个在等
mobile-ask-tell = 告诉 { $agent } 怎么做
mobile-waiting-answer = 等你答复
mobile-answered = 已答复
mobile-reply-queued = 排到这一轮之后…
mobile-reply-steer = 插进这一轮…
mobile-steer = 插话
mobile-queue = 排队
mobile-queued = 排队中
mobile-other-agents = 换成别的 agent
mobile-switch-note = 从下一条消息起，带上目前的对话
mobile-busy-locked = 这一轮结束后才能换
mobile-auto-title = 由 YCode 代为同意
mobile-auto-desc = 只选“允许一次”；问你的问题和“仍然问我的”照样问你。
mobile-auto-section = YCode 代你答
mobile-perm-note = 这是 { $agent } 自己的模式，换了从下一步开始生效。
mobile-context = 上下文
mobile-context-used = 已用
mobile-context-tokens = 这个会话的 token
mobile-context-cost = 费用
mobile-compact = 压缩对话
mobile-compact-desc = 让 agent 把前面的内容总结成一段，腾出上下文
mobile-changed-files = 改了 { $n } 个文件
mobile-more-files = 其余 { $n } 个
mobile-copy = 复制
mobile-copied = 已复制
mobile-output = 输出
mobile-show-all = 显示全部
mobile-new-thread-here = 新会话
mobile-draft-ask = 想让 agent 做什么？
mobile-draft-placeholder = 让 { $agent } 做…
mobile-search-models = 搜索模型
mobile-model-none = 这个 agent 没有报告模型。
mobile-queue-send-now = 立即发送
mobile-queue-edit = 编辑
mobile-queue-held = 排队的消息停住了
mobile-queue-resume = 继续

## 子 agent 和后台任务（一张 sheet，里面跳转）
mobile-activity = 后台
mobile-activity-agents = 子 agent
mobile-activity-tasks = 后台任务
mobile-activity-ended = 刚结束
mobile-activity-none = 后台没有在跑的。
mobile-sub-readonly = 子 agent 的对话，只读。
mobile-sub-open-parent = 回到主会话
mobile-sub-steps = { $n } 步
mobile-sub-tokens = { $n } token
mobile-task-command = 命令
mobile-task-output = 输出
mobile-task-ran = 已运行 { $t }
mobile-task-ran-limit = 已运行 { $t } / { $limit }
mobile-task-stop-sure = 再点一次停止它
mobile-task-gone = 它已经不在跑了。

## 翻译（桌面的：docs/design/agent/translation.md、translation-send.md）
mobile-translation = 翻译
mobile-translate-send = 发送前翻译我的消息
mobile-translate-send-desc = 你发的话先译成英文再给 agent，会话里两份都留着。这是电脑上的设置，桌面上也是它。
mobile-translate-into = 回复译成{ $lang }
