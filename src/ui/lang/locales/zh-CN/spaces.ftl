## 空间：给项目分组（ui/spaces.c、views/spacedlg.c、views/spacepop.c）

space-waiting = { $n } 个等你
space-errors = { $n } 个出错
space-running = { $n } 个运行
space-review = { $n } 个待验收
space-new-name = 新空间
space-name-taken = 已经有同名的空间
space-name-bad = 名字不能为空，最多 40 个字
space-full = 最多 64 个空间
space-gone = 这个空间已经不在了
space-made = 已新建空间“{ $name }”
space-disbanded = 已解散空间“{ $name }”，项目都还在
space-undo = 撤销
space-none = 未分组
space-all = 全部空间
space-new = 新建空间…
space-more = 更多
space-rename = 改名…
space-choose = 选择项目…
space-disband = 解散
space-move-to = 移到空间
space-take-out = 移出空间
space-drop-here = 把图标拖到这里
space-new-title = 新建空间
space-new-desc = 给几个项目起一个名字，放在一起。不改动磁盘上的任何东西。
space-name-hint = 名字
space-choose-title = “{ $name }”里的项目
space-filter = 筛选项目
space-no-match = 没有匹配的项目
space-now-in = 现在在 { $name }
space-chosen = 已选 { $n } 个
space-make = 新建
space-save = 保存
space-rename-title = 空间改名
space-tidy = 按文件夹整理…
space-tidy-title = 按文件夹整理
space-tidy-desc = 上一级文件夹相同的项目放进一个空间。已经在空间里的不动。
space-projects = { $n } 个项目
space-tidy-rest = { $n } 个保持未分组：
space-tidy-ok = 新建 { $n } 个空间
space-tidy-hint = 项目不少了，按文件夹整理一下？
space-tidy-look = 看看
space-tidy-no = 不用
space-put-in = 放进空间
space-put-none = 不放
space-empty = 还没有项目
space-add-tip = 添加项目、新建空间
space-locate = 在会话列表里找到它
threads-all-of-project = 全部会话

## 动态：每个空间里等你、出错、运行、待验收的会话（views/activity.c）

activity-title = 动态
activity-none = 都空闲
activity-more = { $project }：还有 { $n } 条
activity-sent-waits = 它派出去的会话在等你

# 项目组（docs/design/group/group.md PG2、PG5、PG6）
group-new = 新建项目组…
group-new-title = 新建项目组
group-edit-title = 项目组的成员
group-desc = 几个仓库合起来是一个产品：在这里开的会话能到每个成员里干活，默认完全访问。不改动成员的文件夹。
group-name-hint = 产品的名字
group-members-menu = 成员…
group-member-gone = 已从项目列表移除
group-delete = 删除项目组
group-delete-title = 删除项目组？
group-delete-desc = 它的会话会删除，它自己的文件夹移到废纸篓。成员项目、成员里的文件和会话都不受影响。
group-own-folder = 项目组自己的文件夹
group-changed = 有未提交的改动
group-changed-tip = { $name }：{ $n } 个文件，点开看改动
group-not-reverted = 成员项目里的改动不会退回，只退回对话和项目组自己的文件夹。
group-full = 最多 { $n } 个项目组
group-many = 一个项目组最多 { $n } 个成员
group-none = 至少选一个项目
group-gone = 这个项目组已经不在了
group-failed = 没有建成：{ $why }
