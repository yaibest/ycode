## The list of work: what a project has to do, kept by its main conversation (ui/leads.c, views/leadpanel.c and those it names)

lead-title = 清单
lead-open = 打开清单
lead-close = 收起
lead-tab-log = 记录
lead-back = 回到清单
lead-settings = 清单的设置
lead-stop = 停下
lead-go-on = 继续
lead-auto-item = 自己往下做
lead-stopped-by-you = 你停下了。在做的会做完，不开新的。
lead-by-hand-says = 你点哪件，做哪件
lead-first-message = 你发出第一条，它就自己往下做
lead-waits-n = 等你 { $n }
# where a list is only named: the main conversation's row, a notification
lead-waits-in = 清单里有 { $n } 件等你
lead-row-doing = 在做 { $n }
lead-row-stopped = 停着
lead-row-error = 出错了
lead-note-more = 一共 { $n } 件等你
lead-note-rests = { $project }：清单走到头了
lead-note-over = 都做完了。
lead-note-left = 没做完的 { $n } 件，要你定了才往下走。

## Without a main conversation

lead-no-keeper-title = 还没有主会话
lead-no-keeper-says = 有了它，想做什么对它说：它记到这里，排好先后，一件一件让人做，做完了它先看。
lead-make-keeper = 开一个主会话
lead-draft = 新的主会话
lead-draft-says = 想做什么，对它说：它记到清单里，排好先后，一件一件让人做。
lead-keeper-cannot = { $agent } 当不了主会话：它接不了 YCode 的工具。换一个 agent。
lead-tools-off = 设置里的“允许 agent 使用其他会话”关着：主会话要用它来管清单。先打开。

## Its parts

lead-yours = 等你
lead-merge = 合并
lead-merge-all = 全部合并
lead-merge-now = 现在就合
lead-merge-anyway = 照样合
lead-ready = 做好了
lead-doing = 在做
lead-next = 接下来
lead-ideas = 待定
lead-later = 先不做
lead-over = 做完
lead-not-over = 没做完
lead-more = 还有 { $n } 件
lead-left-out = 还有 { $n } 件，太多了，没列在这里
lead-older = 更早的 { $n } 件
lead-older-find = 更早的 { $n } 件，用上面的“找”
lead-idle-stopped = 清单停着。
lead-idle-yours = 都在等上面的。
lead-idle-none = 现在没有在做的。
lead-find = 在清单里找
lead-find-none = 没有找到“{ $q }”。
lead-none = 还没有事
lead-none-says = 对主会话说你想做什么，它记到这里，一件一件做。
lead-none-hand = 在下面加一件，点“开始”才做。
lead-add = 加一件…
lead-add-in = 加到哪个项目

## What one waits for

lead-w-after = 等“{ $title }”
lead-w-clash = 可能和“{ $title }”改同样的地方，等它
lead-w-pile = 做完的 { $n } 件先看过
lead-w-room = 轮到就做
lead-w-crowd = 所有项目里同时在跑的满了（{ $n } 个），空出来就开始
lead-w-start = 等你点“开始”
lead-w-later = 先不做
lead-w-pause = 清单停着
lead-w-now = 马上开始
lead-w-tree = 在准备工作树
lead-w-limit = 额度用完了，过后自己接着做
lead-w-net = 网络断了，过一会儿自己接着做
lead-w-work = 在做
lead-w-fixing = 在改退回来的
lead-w-judge-lead = 做完了，主会话在看
lead-w-judge = 做完了，等你看
lead-w-stuck-lead = 停住了，主会话在看
lead-w-stuck = 停住了
lead-w-gone = 它等的那件不要了
lead-w-yes = 等你点头
lead-w-look = 做完了，等你看一眼
lead-w-merge = 做完了，还没进主分支
lead-w-land = 正在合进主分支
lead-w-busy = 要合了，等项目文件夹里的会话停下
lead-w-lands = 等“{ $title }”先合
lead-w-catch = 主分支有新提交，它在对一遍
lead-w-unmerged = 没合进去
lead-w-held = 等你开口
lead-w-taken = 你接管了
lead-w-permit = 等你批准
lead-w-stopped = 你停下了它
lead-w-command = 等你允许一条命令
lead-s-merged = 在主分支里
lead-s-dropped = 不做了
lead-s-undone = 撤回了
lead-found = agent 发现的

## A card

lead-stuck = 停住了
lead-stuck-lead = 主会话也没有办法。
lead-again = 再试一次
lead-swap = 换人做…
lead-drop = 不做了
lead-gone = 还做吗？
lead-gone-says = 它等的“{ $title }”不要了。
lead-gone-one = 它等的那件不要了。
lead-anyway = 照样做
lead-give-back = 还给它
lead-open-thread = 打开会话
lead-done-look = 做完了，等你看
lead-fine = 可以
lead-see-changes = 看改动
lead-loose = 它没有提交，没有东西可以合。在下面告诉它怎么做。
lead-silent = 问了主会话两次，它都没有表态。
lead-command = 开工前，要在它的工作树里运行这条命令
lead-allow = 允许
lead-halted = 你停下了它
lead-resume = 接着做
lead-resume-words = 接着做。
lead-held = 等你开口
lead-held-says = 交过来之前，你让它先等。
lead-start = 开始
lead-put-off = 先放着
lead-idea-holds = agent 发现的，“{ $title }”在等它
lead-yes = 做
lead-no = 不做
lead-holds = “{ $title }”等它进主分支
lead-looked-holds = “{ $title }”等你看过它
lead-merged = 已经在里面了
lead-unmerged-goes = 好了以后，它自己接着合。
lead-broken = 连着 3 件停住
lead-broken-says = 所以不开新的了。看看是什么原因，再继续。
lead-send = 发送

## A row's buttons and menu

lead-now = 现在就做
lead-now-tip = 现在就做：排到最前
lead-up = 往上一件
lead-down = 往下一件
lead-not-now = 先不做
lead-put-back = 放回去

## 会话里（views/workhead.c）

lead-main = 主会话
lead-to-main = 回主会话
lead-about = 目标和进展
lead-elsewhere = 这一项换了会话做。
lead-say-main = 想做什么、问什么，对主会话说
lead-say-to = 对“{ $title }”说…

## One of them

lead-said = 你的原话
lead-said-tip = 跳到那条消息
lead-from = 哪来的
lead-from-agent = agent 做别的事时发现的。
lead-from-agreed = agent 做别的事时发现的，你点了头。
lead-from-handed = 你自己的一个会话，交过来的。
lead-done-when = 做到什么算完
lead-brief = 做它要知道的
lead-report = 它最后说的
lead-watch = 要留意的
lead-decided = 替你定了
lead-undo-how = 改回来：{ $how }
lead-change = 改掉…
lead-files = 改动 · { $n } 个文件
lead-files-more = 还有 { $n } 个
lead-waits-for = 先等
lead-behind = 在等它的
lead-steps = 步骤
lead-went = 经过
lead-doer = 谁来做
lead-doer-tokens = { $n } token
lead-take-over = 我来接管
lead-halt = 停
lead-want-again = 又想要了
lead-gone-item = 这一件已经不在了。
lead-whole = 看全文

## Changing what was decided, who does it

lead-change-title = 改掉替你定的
lead-change-want = 你要的是
lead-change-hint = 空着就是不要这样，改回来
lead-change-note = 成为排最前的一件。
lead-change-ok = 加到最前面
lead-change-back = 不要“{ $what }”，改回来。
lead-change-to = 不要“{ $what }”，要：{ $want }
lead-swap-title = 换人做
lead-swap-says = “{ $title }”。试过的、哪里不对，会一起交给它。
lead-who-choose = 选一个
lead-swap-agents = Agent
lead-swap-roles = 角色
lead-swap-ok = 换

## The record

lead-week = 这周
lead-week-of = { $day } 起的一周
lead-week-before = 前一周
lead-week-after = 后一周
lead-n-done = 件做完
lead-n-said = 每件你说几句
lead-n-waited = 等你，中间值
lead-n-minutes = { $n } 分钟
lead-n-hours = { $n } 小时
lead-n-returned = 次退回
lead-n-tokens = token
lead-n-lead = 是主会话用的
lead-log-all = 全部
lead-log-decided = 替你定的 { $n }
lead-log-none = 还没有。
lead-log-more = 更早的 { $n } 条
# what happened, then with which one, or what there is to say of it
lead-l-says = { $what }：{ $more }
lead-l-added = 加上
lead-l-found = agent 发现的
lead-l-handed = 交过来
lead-l-yes = 你点了头
lead-l-later = 先不做
lead-l-ready = 放回去了
lead-l-go = 现在就做
lead-l-started = 开工
lead-l-back = 做完，交回来
lead-l-stuck = 停住
lead-l-stopped = 你停下了它
lead-l-again = 换人，从头来
lead-l-passed = 主会话说可以
lead-l-passed-you = 你说可以
lead-l-returned = 主会话退回
lead-l-returned-you = 你说不对
lead-l-looked = 你看过了
lead-l-merged = 进了主分支
lead-l-brought = 合并前先带进了主分支的新提交
lead-l-brought-n = { $n } 个提交
lead-l-brought-conflicts = { $n } 个提交，{ $files } 个文件有冲突
lead-l-holds = 它对过了，接着合
lead-l-dropped = 不做了
lead-l-undone = 撤回
lead-l-decided = 替你定了
lead-l-changed = 改过
lead-l-taken = 你接管了
lead-l-given = 你还给了它
lead-l-spoke = 你对它说
lead-l-agreed = 你允许了
lead-l-keeper = 换了主会话
lead-l-keeper-none = 没有主会话了
lead-l-by-hand = 从这里起手动
lead-l-automatic = 从这里起自动
lead-l-urged = 它没有提交，叫它提交
lead-l-nudged = 又问了主会话一次
lead-l-silent = 主会话没有表态，归你看
lead-l-more = 做完又接着说
lead-l-held = 它等着，你让它等的
lead-l-pause = 你停下了清单
lead-l-goes = 清单接着做
lead-l-broken = 连着 3 件停住，清单停下了

## Its settings

lead-s-how = 怎么做
lead-s-together = 同时做几件
lead-s-together-says = 可能改到同样地方的，还是一件一件来
lead-s-together-less = 少一件
lead-s-together-more = 多一件
lead-s-together-bad = 填 1 到 { $most } 的整数
lead-s-together-most = 最多 { $most } 件，按 { $most } 算
lead-s-together-raised = “agent 启动的会话同时运行的数量”（所有项目合计）也提到了 { $n }
lead-s-together-short = 到不了 { $want } 件：“agent 启动的会话同时运行的数量”（所有项目合计）是 { $n }
lead-s-together-raise = 把它提到 { $want }
lead-s-lands = 自动合并
lead-s-lands-says = 主会话说可以的，直接合进本地主分支。要你看一眼的，等你看过。不推送
lead-s-who = 谁来做
lead-s-who-says = 主会话能按事情另外指定
lead-s-who-same = 照你平时用的（{ $agent }）
lead-s-access = 权限
lead-s-access-same = 照你平时用的
lead-s-access-own = 照你平时用的（{ $mode }）
lead-s-access-full = 不会停下来等你批准
lead-s-access-asks = 会停下来等你批准，你没答的时候它不往下做
lead-s-keeper = 主会话
lead-s-keeper-says = 它长了、想换个 agent，清单不受影响
lead-s-keeper-swap = 换一个会话接着当
lead-s-keeper-none = 还没有
lead-s-keeper-none-says = 有了它，才能自动往下做
lead-s-keeper-make = 开一个

## Handing a conversation over

lead-keep-item = 设为主会话
lead-hand-item = 交给主会话
lead-hand-item-in = 交给“{ $name }”的主会话
lead-hand-title = 交出“{ $title }”
lead-hand-dirty = 它在项目文件夹里改了这些文件，还没提交。交过去会落下它们：先提交。
lead-hand-maybe = 它干活的时候，项目文件夹里的这些文件变了，还没提交。要是它改的，交过去会落下。
lead-hand-files-more = 还有 { $n } 个文件
lead-hand-anyway = 不是它改的，交过去
lead-hand-held = 你最后让它先等：
lead-hand-held-says = 现在就开始，还是等你开口？
lead-hand-close = 知道了
lead-hand-now = 现在开始
lead-hand-wait = 先放着
lead-hand-ok = 交过去了：“{ $title }”

## What was asked could not be done

lead-no-now = 它已经不是那个时候了
lead-no-gone = 它已经不在了
lead-no-full = 清单满了，先做完或去掉几件
lead-no-who = 没有这个 agent 或角色了
lead-no-keeper = 那个会话当不了主会话，也不能当清单上的一件
lead-no-bad = 没看懂要做什么
lead-no-word = 没有送到，连上以后再发一次
