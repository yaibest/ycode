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
