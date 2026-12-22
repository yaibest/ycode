## 侧栏

sidebar-running = { $n } 个运行中
sidebar-add-project = 添加项目…
sidebar-remove-project = 移除项目
sidebar-no-project = 没有项目
sidebar-new-worktree = 在工作树中新建会话
sidebar-new-file = 新建文件
sidebar-new-folder = 新建文件夹
sidebar-collapse = 折叠文件夹
sidebar-locate = 在文件树中显示打开的文件
sidebar-delete-thread = 删除会话
sidebar-no-projects = 添加一个项目文件夹，就可以和 Agent 开始一个会话。
sidebar-no-threads = 还没有会话。按 { $keys } 新建一个。
sidebar-ago-now = 刚刚
sidebar-ago-minutes = { $n } 分钟
sidebar-ago-hours = { $n } 小时
sidebar-ago-days = { $n } 天
sidebar-ago-weeks = { $n } 周

## 会话列表和会话面板

threads-title = 会话
threads-waiting = 等你
threads-chip-approval = 待审批
threads-chip-review = 待验收
threads-show-more = 另外 { $n } 条…
threads-more-search = 搜索 { $project } 的会话
threads-sent-by = 由“{ $name }”派来（{ $n }）
threads-more-options = 更多选项
threads-open = 打开会话
draft-title = 新会话
draft-discard = 丢弃草稿

## 会话页的面板

panel-find = 转到文件（{ $keys }），或输入 > 运行命令
panel-open-label = 打开
panel-new-tab = 新标签页
panel-close = 关闭面板
panel-drawer = 文件、搜索和 Git
panel-toggle = 对话旁边的面板
sidebar-new-bot = 新建 bot…
sidebar-bot-automations = 自动化…
dock-card-working = 工作中
dock-card-waiting = 等你
dock-card-failed = 出错
dock-card-done = 已完成
dock-card-ago = { $when }前
dock-nothing = 没有在做的事
dock-picture-choose = 选择图片…
dock-picture-kinds = 图片
dock-picture-initials = 显示首字母
dock-picture-folder = 从文件夹里找图片
dock-label-set = 命名图标…
dock-label-title = 命名图标
dock-label-desc = 显示在项目图标中间，代替首字母，最多 10 个字，放不下时自动换行。
dock-label-clear = 改回首字母

# 远程桌面（第 19 批，docs/design/remote/desktop.md）：侧栏的区和行
desk-title = 远程桌面
desk-open = 打开远程桌面
desk-opening = 正在向那台电脑要凭据…
desk-off = 那台电脑没有打开“允许远程桌面”（在它自己的设置“设备与远程”里）
desk-os = 那台电脑的系统不能远控（只支持 macOS 和 Windows）
desk-starting = 那台电脑的远程桌面正在启动
desk-failed = 那台电脑的远程桌面没能启动
desk-ssh = 用直连或平台连这台电脑才有远程桌面（SSH 连上的不支持）
desk-view-only = 这台设备只能查看：远程桌面只看不控
desk-no-way = 从这里连不到那台电脑的桌面
desk-back = 回到会话
desk-viewed = { $n ->
   *[other] 本机桌面正被 { $n } 台查看
}
desk-viewed-title = 正在看本机的设备
desk-viewer-see = 只看
desk-viewer-control = 控制中
desk-drop-all = 断开所有
