## 对话

chat-plan = 计划
chat-plan-count = { $done } / { $n }
chat-tool = 工具
chat-thinking = 思考中…
chat-thought = 思考
chat-not-allowed = 未允许
chat-allowed = 已允许
chat-ask-read = 读取文件
chat-ask-edit = 编辑文件
chat-ask-search = 搜索
chat-ask-execute = 终端
chat-ask-fetch = 网络
chat-ask-other = 工具
chat-ask-list = 列出文件
chat-allow-to = 允许 Agent
chat-waiting-answer = 等你答复
chat-tools-read = 读取了 { $n } 个文件
chat-tools-edit = 编辑了 { $n } 个文件
chat-tools-search = 搜索了 { $n } 次
chat-tools-execute = 运行了 { $n } 条命令
chat-tools-fetch = 获取了 { $n } 个网页
chat-tools-other = 调用了 { $n } 个工具
chat-tools-list = 列出了 { $n } 个目录
chat-tools-sep = ，
chat-tool-read-now = 正在读取
chat-tool-read-done = 已读取
chat-tool-edit-now = 正在编辑
chat-tool-edit-done = 已编辑
chat-tool-search-now = 正在搜索
chat-tool-search-done = 已搜索
chat-tool-execute-now = 正在运行
chat-tool-execute-failed = 运行失败
chat-tool-fetch-now = 正在访问
chat-tool-fetch-done = 已访问
chat-tool-list-now = 正在列出
chat-tool-list-done = 已列出
chat-background = { $n } 个后台任务
chat-background-title = 仍在运行
chat-background-agent = 子 agent：
chat-background-ended = { $n } 个后台任务刚结束
chat-background-limit-hours = { $n } 小时
chat-background-limit-minutes = { $n } 分钟
chat-background-limit-seconds = { $n } 秒
chat-background-done = 已完成 · { $t }
chat-background-failed = 失败 · { $t }
chat-background-timeout = 到了时间上限（{ $t }），被停止
chat-background-stopped = 你停止了它
chat-background-agent-stopped = agent 停止了它
chat-background-killed = 被停止 · { $t }
chat-background-gone = 随 agent 进程结束
chat-background-left = 已结束 · { $t }
chat-background-stop-confirm = 停止
chat-background-stop-title = 停止这个后台任务？
chat-tool-agent-now = 正在委派
chat-tool-agent-done = 已委派
chat-ask-agent = 子 agent
chat-agent-steps = { $n } 次工具
chat-tools-agent = 委派了 { $n } 个任务
chat-tool-other-now = 正在调用
chat-tool-other-done = 已调用
chat-file-added = 新文件
chat-file-deleted = 已删除
chat-file-moved = 已移动
chat-files-more = 另外 { $n } 个文件
chat-read-show = 显示读到的内容
chat-read-lines = 第 { $from }–{ $to } 行
chat-search-found = 找到 { $n } 个
chat-diff-cut = 只显示开头（共 { $kb } KB），其余在这一轮的改动里看。
chat-tool-exit = 退出 { $n }
chat-tool-interrupted = 已中断
chat-idle-ask = 你想让我们在 { $project } 中构建什么？
chat-asks-more = 还有 { $n } 个在等
chat-question = 提问
chat-question-step = 第 { $n } / { $all } 个
chat-question-other = 其他：自己写答案
chat-question-secret = 输入答案（不显示）
chat-question-many = 可多选
chat-question-back = 上一个
chat-question-next = 下一个
chat-question-submit = 回答
chat-question-skip = 不回答
chat-question-answered = 已回答
chat-question-skipped = 未回答
chat-turn = 第 { $n } 轮
chat-turn-changes-tip = Agent 在这一轮中改了什么
chat-back = ↺ 回到这里
chat-back-tip = 回到这条消息之前：文件和对话
chat-terminal = 终端
chat-files-beside = 在对话旁边显示文件
chat-add-project = 添加项目
chat-add-project-desc = 选择一个文件夹，会话会在其中运行 Agent。
chat-add-project-action = 添加项目
chat-start = 开始一个会话
chat-start-desc = 选择一个项目，和 Agent 开始一个新会话。
chat-starting = 正在启动 Agent…
chat-first-message = 发送一条消息，在这个项目中启动 Agent。
chat-error = 错误
chat-status-idle = 空闲
chat-status-starting = 启动中
chat-status-translating = 翻译中
chat-status-running = 运行中
chat-status-waiting = 等你答复
chat-status-error = 出错
chat-context-tip = 上下文：{ $used } / { $size } tokens（{ $pct }%）
chat-context-cost = 本次会话费用：{ $cost }
chat-turn-worked = 用时 { $time }
chat-agents-running = { $n } 个子 agent 运行中
chat-agents-done = { $n } 个子 agent 已完成
chat-agents-count = { $n } 个子 agent
chat-agent-tokens = { $n } tokens
chat-agent-earlier = 前面还有 { $n } 步
chat-agent-report = 报告
chat-agent-finished = 完成
chat-agent-failed = 失败
chat-agent-jump = 跳到对话里它的卡片
chat-agent-open = 查看完整对话
chat-agent-nothing = 还没有内容
chat-agent-close = 关闭子 agent 的对话
chat-compacting = 正在压缩上下文…
chat-compacted = 上下文已压缩
chat-compact-failed = 上下文压缩失败
chat-compact-manual = 手动
chat-compact-auto = 自动
chat-compact-tokens = { $before } → { $after } tokens
chat-status-compacting = 压缩中
chat-compact-now = 压缩上下文
chat-queued = 排队中
chat-queued-report = 这一轮结束后交给 agent
chat-queue-edit = 编辑
chat-queue-remove = 删除
chat-queue-send-now = 立即发送
chat-queue-held = 队列已暂停，等你点“继续”。
chat-queue-resume = 继续
chat-steered = 插话
chat-steer-queued = 那一轮已经结束：改为排队
chat-unresponsive = Agent 没有响应停止请求。
chat-force-stop = 强制停止
chat-limit-continue = 额度在 { $time } 重置，到时自动继续。
chat-net-continue = 连接断了，{ $time } 自动继续。
chat-limit-cancel = 不用了
chat-quote = 引用到输入框
composer-stashed = 暂存 { $n }
composer-stash-tip = 用 { $platform ->
    [macos] ⌘S
   *[other] Ctrl+S
} 放在一边的草稿：选一条拿回来
composer-stashed-toast = 草稿已暂存
chat-idle-import = 导入 Claude Code 或 Codex 的已有会话
composer-switch-to = 把这个会话换给
composer-switch-tip = 可以换另一个 agent 接手这个会话：下一条消息会把之前的对话交给它
composer-bot-agent-title = 运行在
composer-bot-agent-follow = 跟着 bot（{ $agent }）
composer-bot-agent-own = 这个对话固定用 { $agent }，不跟 bot 的默认
composer-translate-tip = 你的消息会先译成这种语言再发出（设置 › Agent › 翻译）
chat-worktree-making = 正在创建工作树（{ $branch }），准备好后发送消息。
chat-worktree-cancel = 取消
chat-worktree-failed = 工作树没能创建。
chat-worktree-retry = 重试
chat-worktree-in-project = 改在项目目录里运行
chat-worktree-missing = 工作树的文件夹不见了。
chat-worktree-recreate = 重新创建
composer-switch-next = 下一条消息起由 { $agent } 接手。
composer-direct-named = 这个 agent 派不了活：这次由 YCode 直接交给 { $name }，开一个它自己的会话。
composer-switch-undo = 撤销
composer-auto = YCode 代为同意
composer-auto-hint = 由 YCode 选“允许一次”
composer-auto-mark = { $mode } · 代答
composer-auto-on = YCode 代为同意
composer-auto-off = 由你答复
composer-auto-count = 这个会话里 YCode 已代为同意 { $n } 次
composer-auto-from-now = 以后由 YCode 代为同意
composer-switch-keep = 不换
chat-handoff-show = 查看发送的内容
chat-handoff-hide = 收起发送的内容
chat-sub-running = 在跑
chat-sub-idle = 停着
chat-sub-stop = 停止它
chat-sub-list = 子 agent
chat-sub-list-running = { $n } 个 · { $r } 个在跑
chat-sub-remove = 从列表移除
chat-sub-clear = 清除已结束
chat-sub-clear-tip = 把已结束的子 agent 从列表里移除（它们的对话仍保留）
chat-driven-count = 派出 { $n } 个
chat-driven-running = 派出 { $n } 个，{ $r } 个在跑
chat-named-show = 附给 agent 的说明
chat-named-hide = 收起附给 agent 的说明
chat-handoff-whole = 整个对话都发过去了。
chat-handoff-omitted = 省略了较早的 { $n } 条，agent 可以用 read_thread 读取。
chat-back-fresh = ↺ 回到这里（重新开始会话）
chat-back-fresh-tip = 在新会话里回到这条消息之前：agent 自己回退不到这里，会带着到这里为止的对话重新开始，失去它原来的内部上下文
chat-report-from = 来自 YCode：这个会话启动的会话的报告
chat-find = 在这个对话里查找
chat-find-prev = 上一个
chat-find-next = 下一个
chat-find-close = 关闭
chat-background-output = 查看完整命令和输出
chat-background-stop = 停止它
chat-background-no-output = 还没有输出。
chat-worktree-setup-failed = 工作树建好了，但 setup 命令失败了。消息先等着。
chat-worktree-setup-again = 再运行一次 setup
chat-worktree-setup-skip = 不管它，继续
chat-answered-by = 由 { $name } 回答
chat-its-agent = 它的 agent
chat-driven-by = 由“{ $name }”调度：有话请对它说。
chat-driven-open = 打开它
chat-take-over = 接管
chat-sent-out = 派出 { $n } 个
chat-sent-running = { $n } 个在跑
chat-send-direct = 直接交给它
chat-sent-card = 已派出
chat-sent-waiting = 等你
chat-sent-turns = { $n } 轮
chat-quote-jump = 跳到被引用的回复
chat-quote-more = 展开
chat-quote-less = 收起
chat-to-end = 回到最新
chat-card-report = 报告
chat-card-task = 任务
chat-card-more = 追加的指令
chat-card-taken = 已接管
chat-card-from = 来自“{ $name }”
chat-card-end-done = 完成
chat-card-end-error = 出错结束
chat-card-end-stopped = 已停止
chat-card-end-waiting = 在等你
chat-card-context = 上下文 { $used } / { $size }
chat-card-files = 改了 { $n } 个文件
chat-card-branch = 分支 { $name }
chat-card-more-text = 展开全部
chat-card-less-text = 收起
chat-card-cut = 只显示到这里（全文 { $size }），其余在它的会话里
chat-card-raw = 发给 agent 的原文
chat-card-open-from = 打开“{ $name }”
chat-card-continue = 重启后继续
chat-card-interrupted = YCode 退出时被中断
chat-continue = 继续
chat-account-go-on = 用现在的账号继续
chat-context-spent = 这个会话一共：{ $n } tokens{ $cost }
chat-context-kids = 它派出去的会话一共：{ $n } tokens{ $cost }
chat-card-spent = { $n } tokens
chat-card-spent-usd = { $n } tokens · { $cost }
chat-card-in-all = 一共 { $n }
chat-driven-by-talk = 由“{ $name }”调度；你在这里说的话它也会知道。
chat-taken-from = 你从“{ $name }”那里接管了这个会话。
chat-give-back = 还给它
chat-card-said = 人说了
chat-card-back = 交还
chat-card-progress = 进展
chat-card-ask = 在问你
chat-card-look = 派去查的带回来的
chat-card-left = 清单里还没定的
chat-card-merged = 已合进主分支
chat-card-ended = 后台任务
chat-card-end-late = 超时
chat-card-end-failed = 失败
chat-card-no-output = 没有输出。
chat-card-item = 在清单里看
chat-card-dirty = { $n } 个文件未提交
chat-card-ahead = 分支上 { $n } 个提交
chat-card-git-late = 改动数没算出来
# 回复的翻译（docs/design/agent/translation.md）
chat-translate = 翻译
chat-translate-stop = 停止翻译
chat-translate-show = 显示译文
chat-translate-hide = 收起译文
chat-translate-retry-tip = 翻译失败，点击重试
chat-translation-head = 译文 · { $lang }
chat-translate-failed = 翻译失败
chat-translate-retry = 重试
chat-translate-cut = 原文过长，只翻译了前面一部分。
seltr-cut = 选中的内容过长，只翻译了前 8 KB。
seltr-sent = 已发给 { $name }
seltr-sent-host = 已发给 { $name }（{ $host }）
seltr-confirm = 选中的文字会发给 { $name }（{ $host }）翻译。编辑器和终端里的内容可能含有密钥或不对外的代码。
seltr-confirm-yes = 翻译
# 发送前翻译你的消息（docs/design/agent/translation-send.md）
chat-sent-translating = 正在译为{ $lang }…
chat-sent-translated = 已译为{ $lang }发出
chat-sent-head = 发给 agent 的译文 · { $lang }
chat-sent-failed = 翻译失败，消息还没有发出去
chat-sent-retry = 重试
chat-sent-original = 发送原文
chat-sent-as-written = 没有翻译，已发送原文
composer-role = 角色
composer-roles = 角色
composer-bot = Bot
composer-bots = Bot
composer-bot-goes = 和它开一个新对话

# plan 25: ycode's own tools' rows (views/ownrow.c)
chat-own-read-now = 正在读会话
chat-own-read-done = 读了会话
chat-own-read-fail = 没读到会话：
chat-own-start-now = 正在派出
chat-own-start-done = 派出了
chat-own-start-fail = 没派出去：
chat-own-send-now = 正在对「{ $name }」说：
chat-own-send-done = 对「{ $name }」说：
chat-own-send-fail = 没能对「{ $name }」说：
chat-own-wait-now = 正在等
chat-own-wait-done = 等了
chat-own-wait-fail = 没能等它：
chat-own-stop-now = 正在停掉
chat-own-stop-done = 停掉了
chat-own-stop-fail = 没能停掉：
chat-own-tell-now = 正在回话给「{ $name }」：
chat-own-tell-done = 回话给「{ $name }」：
chat-own-tell-fail = 没能回话：
chat-own-threads-now = 正在列出会话
chat-own-threads-done = 列出了 { $n } 个会话
chat-own-threads-fail = 没能列出会话：
chat-own-roles-now = 正在看可以派活的
chat-own-roles-done = 看了可以派活的 { $n } 个
chat-own-roles-fail = 没能看可以派活的：
chat-own-projects-now = 正在列出项目
chat-own-projects-done = 列出了 { $n } 个项目
chat-own-projects-fail = 没能列出项目：
chat-own-search-now = 正在搜以前的对话：
chat-own-search-done = 搜了以前的对话：
chat-own-search-fail = 没能搜以前的对话：
chat-own-search-found = { $n ->
    [0] 没有找到
   *[other] { $n } 处
}
chat-own-worktree-now = 正在建工作树
chat-own-worktree-done = 建了工作树
chat-own-worktree-fail = 没能建工作树：
chat-own-look-now = { $n ->
    [1] 派了一个去查：
   *[other] 派了 { $n } 个去查
}
chat-own-look-done = { $n ->
    [1] 派了一个去查：
   *[other] 派了 { $n } 个去查
}
chat-own-look-fail = 没能派人去查：
chat-own-look-back = { $n } 个回来了
chat-own-look-not = { $n } 个没查到结果
chat-own-look-not-one = 没查到结果
chat-own-look-waits = 排队中
chat-own-look-web = 查网页
# 清单：做得最多的那一样；只有一件时后面跟着它的标题
chat-woke-now = { $n ->
    [0] 正在看清单
   *[other] 正在看 { $n } 件
}
chat-woke-now-one = 正在看“{ $title }”
chat-woke-before = 看过 { $n } 件
chat-woke-n = 看过 { $n } 件：{ $what }
chat-woke-one = 看过“{ $title }”：{ $what }
chat-woke-left = 提醒过它：清单里还有没定的
chat-woke-passed = { $how ->
    [one] 通过
    [all] 都通过
   *[some] { $n } 件通过
}
chat-woke-back = { $how ->
    [one] 退回了
    [all] 都退回了
   *[some] { $n } 件退回
}
chat-woke-off = { $how ->
    [one] 不做了
    [all] 都不做了
   *[some] { $n } 件不做了
}
chat-woke-undecided = { $how ->
    [one] 还没定
    [all] 都还没定
   *[some] { $n } 件还没定
}
chat-own-worklist-now = 正在看清单
chat-own-worklist-done = 看了清单
chat-own-worklist-one = 看了清单里的
chat-own-worklist-fail = 没能看清单：
chat-own-steps-now = 正在说做到哪一步
chat-own-steps-done = 步骤都做完了
chat-own-steps-at = 做到
chat-own-steps-fail = 步骤没记下：
chat-own-task-now = 正在放到后台跑：
chat-own-task-done = 放到后台跑：
chat-own-task-ran = 在后台跑完：
chat-own-task-broke = 在后台跑失败：
chat-own-task-fail = 没能放到后台跑：
chat-own-tasks-now = 正在看后台任务
chat-own-tasks-done = 看了后台任务
chat-own-tasks-one = 看了后台任务：
chat-own-tasks-on = 还在跑
chat-own-tasks-fail = 没能看后台任务：
chat-own-work-now = 正在改清单
chat-own-work-done = 改了清单
chat-own-work-fail = 清单没改成：
chat-own-work-add = { $n ->
    [1] 加进清单：
   *[other] 清单里加了 { $n } 件
}
chat-own-work-return = { $n ->
    [1] 退回：
   *[other] 退回了 { $n } 件
}
chat-own-work-pass = { $n ->
    [1] 通过：
   *[other] 通过了 { $n } 件
}
chat-own-work-merge = { $n ->
    [1] 让它合进主分支：
   *[other] 让 { $n } 件合进主分支
}
chat-own-work-again = { $n ->
    [1] 重新开始：
   *[other] 重新开始了 { $n } 件
}
chat-own-work-start = { $n ->
    [1] 先做：
   *[other] 先做 { $n } 件
}
chat-own-work-change = { $n ->
    [1] 改了清单里的：
   *[other] 改了清单里的 { $n } 件
}
chat-own-work-drop = { $n ->
    [1] 不做了：
   *[other] { $n } 件不做了
}
chat-own-work-decide = { $n ->
    [1] 替你定了：
   *[other] 替你定了 { $n } 件事
}
chat-own-work-stop = 停下了清单
chat-own-work-go = 让清单接着走
chat-own-work-hand = 把清单改成手动
chat-own-work-auto = 把清单改成自动
chat-own-work-more = 另有 { $n } 处
chat-own-ssh-hosts-now = 正在列出服务器
chat-own-ssh-hosts-done = 列出了 { $n } 台服务器
chat-own-ssh-hosts-fail = 没能列出服务器：
chat-own-ssh-input-now = 正在向「{ $name }」输入：
chat-own-ssh-input-done = 向「{ $name }」输入了：
chat-own-ssh-input-fail = 没能向「{ $name }」输入：
chat-own-ssh-output-now = 正在读输出：
chat-own-ssh-output-done = 读了输出：
chat-own-ssh-output-fail = 没能读输出：
chat-own-ssh-list-now = 正在列出
chat-own-ssh-list-done = 列出了
chat-own-ssh-list-fail = 没能列出 { $name }：
chat-own-ssh-get-now = 正在从 { $name } 下载
chat-own-ssh-get-done = 从 { $name } 下载了
chat-own-ssh-get-fail = 没能从 { $name } 下载：
chat-own-ssh-put-now = 正在上传到 { $name }
chat-own-ssh-put-done = 上传到了 { $name }
chat-own-ssh-put-fail = 没能上传到 { $name }：
chat-own-ssh-entries = { $n } 项
chat-own-ssh-on = 转到后台继续
chat-own-ssh-gone = 已删除的服务器
chat-own-ssh-file = 打开文件
chat-own-ssh-folder = 打开服务器上的这个文件夹
chat-own-ssh-log = 操作记录
chat-own-to-origin = 到派它的会话「{ $name }」
chat-own-autos-now = 正在看自动化
chat-own-autos-done = 看了自动化
chat-own-autos-fail = 没能看自动化：
chat-own-auto-new-now = 正在建自动化
chat-own-auto-new-done = 建了自动化
chat-own-auto-new-fail = 没能建自动化：
chat-own-auto-new-ask = 提出建自动化
chat-own-auto-change-now = 正在改自动化
chat-own-auto-change-done = 改了自动化
chat-own-auto-change-fail = 没能改自动化：
chat-own-auto-change-ask = 提出改自动化
chat-own-auto-delete-now = 正在删自动化
chat-own-auto-delete-done = 删掉了自动化
chat-own-auto-delete-fail = 没能删自动化：
chat-own-auto-delete-ask = 提出删掉自动化
chat-own-ask-now = 正在问你
chat-own-ask-done = 问了你
chat-own-ask-fail = 没能问你：
chat-own-purpose-now = 正在写它是谁
chat-own-purpose-done = 写下了它是谁
chat-own-purpose-fail = 没能写它是谁：
chat-own-purpose-ask = 提出改“它是谁”
chat-own-remember-now = 正在记
chat-own-remember-done = 记住了
chat-own-remember-fail = 没能记住：
chat-own-remember-ask = 提出记住
chat-own-forget-now = 正在忘掉
chat-own-forget-done = 忘掉了
chat-own-forget-fail = 没能忘掉：
chat-own-intro-now = 正在记下项目是什么
chat-own-intro-done = 记下了项目是什么
chat-own-intro-fail = 没能记下项目是什么：
chat-own-reply-now = 正在回给 { $name }
chat-own-reply-done = 回给了 { $name }
chat-own-reply-fail = 没能回复：
chat-own-reply-there = 渠道
chat-own-to-memory = 打开它的记忆
chat-own-to-autos = 打开它的自动化
chat-own-to-bot = 打开它的设置
chat-own-nth = 会话 { $n }
chat-own-gone = 这个会话已删除
chat-own-close = 关闭右侧的会话
chat-own-more = 还有 { $n } 个，在原始输出里
chat-own-raw = 原始输出
chat-own-end-late = 还没完
chat-own-open-main = 在主栏打开
chat-own-sent-many = 派出了 { $n } 个会话
chat-own-making = 正在准备工作树
chat-own-changes = 看改动
chat-own-stop = 停止

# 要用 YCode 自己的工具时问的：做什么，然后是各个参数
chat-own-ask-about = { $what }：{ $name }
chat-own-ask-read = 读另一个会话
chat-own-ask-start = 派一个新会话去做
chat-own-ask-send = 给另一个会话发消息
chat-own-ask-wait = 等另一个会话
chat-own-ask-stop = 停掉另一个会话
chat-own-ask-tell = 回话给派它的会话
chat-own-ask-threads = 列出会话
chat-own-ask-roles = 看有谁可以派活
chat-own-ask-projects = 列出项目
chat-own-ask-search = 搜以前的对话
chat-own-ask-worktree = 建一个工作树
chat-own-ask-look = 派人去查
chat-own-ask-look-code = 看代码
chat-own-ask-look-web = 查网页
chat-own-ask-worklist = 看清单
chat-own-ask-work = 改清单
chat-own-ask-steps = 说做到哪一步
chat-own-ask-run = 在后台跑一条命令
chat-own-ask-tasks = 看它的后台任务
chat-own-ask-what = 做什么
chat-own-ask-command = 命令
chat-own-ask-every = 隔多久再跑
chat-own-ask-seconds = { $n } 秒，直到退出码是 0
chat-own-ask-limit = 最多跑
chat-own-ask-minutes = { $n } 分钟
chat-own-ask-other = 用 YCode 的 { $name }
chat-own-ask-who = 派给
chat-own-ask-mode = 权限
chat-own-ask-mode-same = 和这个会话一样
chat-own-ask-where = 在哪里
chat-own-ask-where-new = 它自己的新工作树
chat-own-ask-where-folder = 项目文件夹
chat-own-ask-where-role = 按角色的设置
chat-own-ask-thread = 会话
chat-own-ask-task = 任务
chat-own-ask-message = 消息
chat-own-ask-project = 项目
chat-own-ask-notify = 做完报告
chat-own-ask-steer = 插进正在跑的一轮
chat-own-ask-reply-to = 回答第几个问题
chat-own-ask-branch = 分支
chat-own-ask-base = 从哪里开始
chat-own-ask-base-now = { $branch } 现在的提交
chat-own-ask-base-head = 它所在文件夹的最后一次提交
chat-own-ask-carry = 没提交的改动
chat-own-ask-carry-yes = 复制一份带过去
chat-own-ask-carry-no = 不带
chat-own-ask-setup = Setup
chat-own-ask-setup-runs = 会在里面跑：{ $command }
chat-own-ask-setup-not = 不跑，你还没同意过：{ $command }
chat-own-ask-then = 建好后 agent 会进入这个文件夹，不再问一次。
chat-own-ask-yes = 是
chat-own-ask-no = 否
chat-own-ask-all = 参数
chat-own-ask-cut = 这里只显示了开头，完整的请求太长。
