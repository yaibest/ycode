# 正确性缺陷（A）

[设计总览](../README.md) · 计划：[第 1 批](../../plans/01-correctness.md)、[第 2 批](../../plans/02-reclaim-deadlines.md)

## 原则

- 失败不能被显示成“没有数据”。计算函数区分三种结果：成功（哪怕是空）、失败（带原因）、不适用（比如不是仓库）。
- 丢用户内容的路径优先于一切：未保存的改动、别的会话的文件。
- 每修一条都加一个会因为它而失败的断言（自测或单元测试），并确认那个断言在修之前确实失败。

## 条目

| 编号 | 问题 | 做法 | 级 | 量 | 依据 |
|---|---|---|---|---|---|
| A1 | Git 视图不显示工作区的改动。`ui/model.c` 三处（940、967、1003）在 `M.diff_thread == 0` 时不订阅，而 0 正是“文件夹的工作区”；键（`changes_key`）已按 root，判断没跟着改 | 三处都换成“有没有目标”：`M.diff_turn ? M.diff_thread : M.diff_root` 非 0，`diff_loading` 同样。自测：没有选中会话、只有项目时进 Git 视图，断言 `M.ndiff` 等于 `git status` 的行数 | P0 | 小 | 实测 |
| A2 | Linux 包里 `yc_run` 的 `cwd` 被静默忽略：`os/proc_posix.c:73` 只在 glibc ≥ 2.29 编译 `addchdir_np`，打包镜像是 2.28，musl 也没有。git、格式化、搜索的文件列表都在错误的目录执行 | 非 Apple 平台不用 `posix_spawn`：`fork` 后在子进程里 `setpgid`、`dup2`、`chdir`、`execve`（都 async-signal-safe）。`chdir` 失败时子进程以 127 退出，父进程报错。`test_proc` 加一条“在临时目录里跑 `pwd`”，这样 Docker 里跑单元测试（T7）能拦住 | P0 | 小 | 已核 |
| A3 | 停放区 32 个全是未保存文档时，第 33 个被 `close_doc()` 并删掉备份（`editor.c:285`、`:362`），未保存的改动丢失 | `close_doc` 分两种：干净的照旧删备份；有未保存改动的先发一次带全文的 `CMD_BACKUP_SAVE` 再释放，下次打开从备份恢复（这条路已有）。停放区另加字节上限（256 MB），超了同样“写备份后释放” | P0 | 小 | 已核 |
| A4 | git 失败被显示成空：status、文件索引、分支、搜索的文件列表在超时或输出超限时返回空（`files.c:322`、`:129`、`jobs.c:318`、`search.c:35`） | 四个计算函数按上面的三种结果返回；失败走 `RES_ERROR`，界面保留旧数据并标过期。文件索引超限时改成真的截断：`yc_run` 加“超限时保留已读部分”的选项，和 `files.c:129` 的注释一致 | P1 | 中 | 审计 |
| A5 | 资源出错不重试：`core/res.c:185` 发一次 `RES_ERROR` 就结束，UI 停在错误状态 | `core/res.c` 给条目加重试。错误分暂时性（超时、`index.lock`、EAGAIN、被取消、被调度器挤掉）和永久性；暂时性的在还有订阅者时按 1、2、4…30 秒退避重算。第一次失败就发 `RES_ERROR`（带“正在重试”），成功后照常发新版本。重试次数进指标；自测用一个会失败两次的假 git | P1 | 中 | 已核 |
| A6 | 保存和全局替换的“临时文件 + 改名”会把符号链接换成普通文件，没有 fsync（`files.c:145`、`search.c:244`） | 合成一个 `yc_write_atomic`：先 `realpath`，临时文件建在目标所在目录，fsync 后对真实路径改名，保留原文件的权限位 | P1 | 小 | 审计 |
| A7 | 关闭的终端只 `waitpid(WNOHANG)` 一次（`pty_posix.c:47`），可能留僵尸进程 | pid 进“待回收”表，由已有的 500 ms 定时器继续 `waitpid`；2 秒后还在就 SIGKILL 进程组。表的上限就是终端数的上限 | P2 | 小 | 审计 |
| A8 | core 仍直接发英文：`jobs.c:266–294`（“Pulled.”“Committed.”）、`gitops.c` 的错误、`providers.c:79`、`accounts.c:63`、`os/trash_*.c` | 逐个换成 `YC_T("core-…")`，`core.ftl` 加条目。`check-deps.sh` 加粗检查：`yc_toast(` 的实参是字符串字面量就报 | P2 | 小 | 审计 |
| A9 | 界面英文字面量：大纲和快速打开里的符号种类名（`files.c:799`、`picker.c:627`）；输入框的 “worktree”（`composer.c:575`） | UI 里按种类取 `TR(...)`，`yc_symbol_kind_name` 只留给测试。“worktree”那一处随工作树界面改掉（[`worktree/bring-back-ui.md`](../worktree/bring-back-ui.md)） | P3 | 小 | 已核 |
| A10 | 登录 shell 的输出没有上限；shell 关了 stdout 但不退出时 `waitpid` 没有超时（`os/env.c:82`、`:87`） | 输出上限 1 MB，超了就用启动时的环境并提示；`waitpid` 改成带 5 秒截止的轮询后杀掉 | P2 | 小 | 审计 |
| A11 | 回退会冲掉同一个文件夹里别人的改动：`yc_git_restore`（`gitops.c:419`）把整个文件夹恢复成快照并删掉快照里没有的文件，`cmd_revert`（`core.c:615`）不检查文件夹是否还有别的会话、或用户之后改过 | 回退前比较“这个会话最后一个 checkpoint”和现在的工作区：一致就照旧；不一致时确认框写明“还有 N 个文件在这之后被改过”，默认只回退对话。同一文件夹有别的会话在运行时不提供恢复文件。独占工作树的会话不受影响 | P1 | 中 | 已核 |

## 各条的验收

| 编号 | 怎么算修好 |
|---|---|
| A1 | 新场景在修之前失败、修之后通过；DIFFSPLIT、GITREPOS 的等待改成超时即失败（T1） |
| A2 | `ycode_unit` 在 AlmaLinux 8 的打包镜像里通过，含新的 `pwd` 用例 |
| A3 | 自测：32 个未保存文档后再开一个，被挤出的那个重新打开时内容还在 |
| A4 / A5 | 假 git 超时：界面保留旧列表并标过期，不出现“没有改动”；恢复后自动出新数据 |
| A6 | 单元测试：对符号链接保存后链接还在、目标内容变了、权限位不变 |
| A11 | 自测 REVERTSHARED：两个会话共用文件夹时默认只回退对话 |
