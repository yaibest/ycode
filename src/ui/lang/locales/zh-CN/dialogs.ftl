## 对话框

dialog-add-project = 添加项目文件夹
dialog-trust-title = 信任这个文件夹吗？
dialog-trust-desc = 在这里运行的 Agent 可以读取和修改其中的文件、运行命令，还可能不经询问就启动文件夹里配置的 hook 和 MCP 服务器。只有信任其中的内容时才添加。
dialog-trust-ok = 信任并添加
dialog-remove-project-title = 移除项目？
dialog-remove-project-desc = 它的会话会从 ycode 中删除，文件夹里的文件不受影响。
dialog-trash-title = { $platform ->
    [windows] 把这个文件移到回收站？
   *[other] 把这个文件移到废纸篓？
}
dialog-trash-desc = { $platform ->
    [windows] 它不在 git 中：回收站是它唯一会留存的地方。
   *[other] 它不在 git 中：废纸篓是它唯一会留存的地方。
}
dialog-discard-title = 放弃更改？
dialog-discard-desc = 文件会回到上次提交时的样子，暂存区也一样。此操作无法撤销。
dialog-rename-thread = 重命名会话
dialog-revert-title = 回退到这里？
dialog-revert-desc-turn = 文件会回到这一轮之后的样子，Agent 也会忘记此后的对话。之后的消息会被删除。那条消息会回到输入框，改了可以再发。选“保留文件”则文件保持现在的样子。
dialog-revert-desc-start = 文件会回到第一条消息之前的样子，Agent 也会忘记此后的对话。之后的消息会被删除。那条消息会回到输入框，改了可以再发。选“保留文件”则文件保持现在的样子。
dialog-revert-ok = 回退
dialog-revert-keep = 保留文件
import-title = 导入会话
import-desc = Claude Code 和 Codex 保存在这台电脑上的会话。导入后在这里显示原来的对话，下一条消息接着那个会话做。
import-search = 按标题或文件夹搜索
import-one = 导入
import-open = 打开
import-none = 没有找到会话
import-none-desc = Claude Code 的会话在 ~/.claude/projects，Codex 的在 ~/.codex/sessions。
import-no-match = 没有匹配的会话。
dialog-quit-all-title = 完全退出？
dialog-quit-all-desc = 还有 { $n } 个会话在运行。完全退出会结束它们的 agent 和所有终端。只关窗口的话，它们会在后台继续。
dialog-quit-all-ok = 完全退出
dialog-revert-fresh-desc-turn = 文件回到那一轮之后的样子，之后的消息被删除。agent 自己回退不到这里，所以下一条消息会开一个新会话，并带上到这里为止的对话；它在那之后的内部上下文会丢失。这条消息回到输入框，可以修改后再发。“保留文件”让文件保持现在的样子。
dialog-revert-fresh-desc-start = 文件回到第一条消息之前的样子，所有消息被删除。下一条消息起 agent 开一个新会话。这条消息回到输入框，可以修改后再发。“保留文件”让文件保持现在的样子。
dialog-stop-title = 停止这个会话？
dialog-stop-desc = 它的 agent 启动的会话还在运行：
dialog-stop-children = 一起停止
dialog-stop-ok = 停止
dialog-revert-since = 这个文件夹里有 { $n } 个文件在这个会话的最后一轮之后被改过（你自己或别的会话）。恢复文件会把这些也撤掉。
dialog-revert-other-runs = 有别的会话正在这个文件夹里工作：只回退对话，文件保持现在的样子。
