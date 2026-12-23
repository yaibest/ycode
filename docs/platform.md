# 平台陷阱（子进程、PTY、权限、签名）

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 平台陷阱

实现文件（都在 `third_party/ybase/src/os/`）：`proc_posix.c` / `proc_win.c`、`pty_posix.c` / `pty_win.c`、`win32.c`、`env.c`。

- **GUI 启动拿不到 shell 的 PATH。** 从 Dock 或开始菜单启动时，应用没有用户 shell 里的 PATH，启动时要用 `$SHELL -i -l -c` 捕获一次环境并缓存。捕获在 core 的单独线程里做（`core.c` 的 `env_thread`）。读数据库、列目录、读写文件这些用不到它的照常立即处理；要启动程序的命令（agent、终端、git、格式化、搜索、废纸篓，见 `needs_env`）在它就绪前按顺序排队，就绪后再执行；需要 git 的资源（改动行标记、分支……）先记下，就绪后再算。环境只能在 `yb_env_ready()` 之后读（它在另一个线程里写入）。shell 配置慢时（1 秒以上），会话、文件树和文件也是秒出。**上次的环境存盘**（V11，2026-12-04）：捕获到的环境（shell 自己的，或从终端启动时继承的；超时退回的那份不存）在捕获线程上写进 `<数据目录>/env.cache`（`base/envfile.c` 的格式：版本、shell 路径、写下的时间，再是每条 `名=值` 以 NUL 结尾；0600，先建空文件再 `yb_fs_write_atomic`，因为里面有 shell 导出的 token）。core 启动时如果它可用（同一个 `$SHELL`、7 天内、不超过 1 MB、每条都完整），先用它，`yb_env_ready()` 立即为真，排队的命令和要 git 的资源不用等 shell（本机 shell 0.8–4.8 s）；shell 照常在后台捕获，回来后整份换上（`os/env.c` 的 `publish`：读的一方在锁里取当前那份，旧的不释放，一次运行最多两份，几 KB），不同的话 agent 目录和要启动程序的资源重算（`yc_res_env_changed`），再写回文件。Windows 不用（环境直接继承）。`YCODE_NO_ENV_CACHE=1` 不读它。测试：`test_envfile`、`fuzz_envfile`；`run.sh` 的“the environment kept on disk”用一个 3 s 才回答的 shell 启动两次：第一次 agent 列表约 3.3 s 才到，第二次 0 ms。
- **git 输出的路径一律是 UTF-8**（2026-12-15）：git 默认 `core.quotePath=true`，不带 `-z` 的输出（`ls-files`、`status --porcelain`、diff 的文件头、`--stat`）里非 ASCII 的文件名会写成 `"\344\270\255\346\226\207.txt"`，@ 文件列表、文件索引里的中文名因此显示成编码。`os/proc.c` 的 `yb_run_env_extra` 给 ycode 起的每个 git 加 `GIT_CONFIG_PARAMETERS='core.quotepath=false'`（旧的 `key=value` 写法，老 git 也认；登录 shell 里的同名变量本来就被 `git_drop` 去掉）。含 `"`、`\`、控制字符的名字 git 照样加引号。测试：`test_proc`（中文文件名的 `ls-files`）。
- **Windows 子进程**：
  - 用 `STARTUPINFOEXW` 加 `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` 控制句柄继承。
  - 每个 agent 一个不允许 breakaway 的 Job Object，才能杀掉整棵进程树（libuv 的全局 job 允许 breakaway）。
  - 自己按 PATHEXT 解析可执行文件路径（libuv 不处理 PATHEXT）。
- **`.cmd` 脚本与 BatBadBut**：npm 安装的 CLI 在 Windows 上多是 `.cmd` 脚本，经 `cmd.exe` 传参有注入风险。尽量解析成 `node.exe` 加脚本路径直接启动；用户输入一律走 stdin，不拼进命令行参数。
- **ConPTY**：管道必须同步读写，每个会话的输入和输出各占一个线程；`ClosePseudoConsole` 可能阻塞，要在 UI 线程之外调用，并持续读输出直到管道断开。需要较新行为时，随应用附带 NuGet 包里的 `conpty.dll` 和 `OpenConsole.exe`。
- **macOS 后台进程的隐私权限**：`ycode --core` 用 `responsibility_spawnattrs_setdisclaim` 拉起时它自己负责（访问“文稿”等记在它名下，不随窗口进程），但只对 app 包里的可执行文件这样做：开发构建（`build/ycode`，在 `/Volumes/WorkSpace` 这样单独的卷上）带 disclaim 时会卡在 dyld 打开自己（在等“可移除的卷”的授权提示），2026-11-28 实测。`YCODE_CORE_DISCLAIM=0/1` 可以强制。
- **macOS 隐私权限（TCC）和签名**（2026-11-29，设置的“权限”页 `views/permsview.c`、`os/perms.h`、core 的 `fs/perms.c`）：权限记在“负责进程”名下：从 YCode.app 启动时是 ycode（core 被 disclaim，agent、终端、git 都算 ycode 的）；直接运行 `build/ycode` 时是启动它的终端（`yb_perm_owner`，页面上写明是哪个 app）。TCC 按签名认 app：ad hoc 签名的指定要求是 cdhash，**每次构建都变，系统会忘掉已给的权限、重新询问**；`tools/make-dev-cert.sh` 在单独的 keychain（`~/Library/Keychains/ycode-dev.keychain-db`，密码写在脚本里，只放这张证书，不要管理员密码）里建一张自签名、不受信任的“ycode dev”证书，codesign 按 SHA-1 用它签，指定要求变成“identifier + 证书 leaf”，构建之间不变（`--remove` 删掉并恢复 keychain 列表）。页面（RK_PERMS 和窗口自己读的，都不弹窗）：权限记在谁名下和签名、完全磁盘访问（读 `~/Library/Application Support/com.apple.TCC/TCC.db`）、通知（`yb_notify_status` / `_request`）、录屏与系统录音 / 辅助功能（core 用不弹窗的 `CGPreflightScreenCaptureAccess` / `AXIsProcessTrusted` 读，放进 RK_PERMS；agent 截屏录屏、UI 自动化要用）、App 管理 / 开发者工具 / 本地网络 / 自动化（系统不给状态，只打开对应的系统设置面板；App 管理是 agent 或构建脚本更新、替换、删除别的 app 时要的，2026-12-11 加）；页面开着时每 2 s 重读一次。不逐个列文件夹（桌面、文稿、其他磁盘）：第一次用到时系统自己会问（2026-11-29 用户决定），`Info.plist` 有各项的用途说明。自测 PERMS。
- **macOS 分发**：Developer ID 签名 + hardened runtime + notarytool 公证 + staple。不能开 App Sandbox（要启动用户安装的 CLI），所以不上 Mac App Store。

- **Linux 上的 `yb_run` 用 fork + exec**（A2，2026-11-30）：glibc 2.29 之前和 musl 没有 `posix_spawn_file_actions_addchdir_np`，打包镜像是 2.28，原来 `cwd` 被悄悄忽略。macOS 仍用 `posix_spawn`（`POSIX_SPAWN_CLOEXEC_DEFAULT`）；别的平台 fork 后在子进程里只调 async-signal-safe 的 `setpgid`、`open`、`dup2`、`close`、`chdir`、`execve`，进不了目录就以 127 退出（调用方当作失败）；父进程也 `setpgid` 一次。管道两端都设 `FD_CLOEXEC`。`tools/package-linux.sh` 构建后先在镜像里跑 `ycode_unit`（T7），失败就不打包。

## Windows 实机：MSVC 构建（第 7 批线 C 第 1 步，2026-12-01）

在 `ssh 102windev`（Windows，VS 2022 Build Tools 的 MSVC 14.44 + Windows SDK 10.0.26100，CMake 4.4，git，Python）上用 `cmake -S . -B build -G "Visual Studio 17 2022" -A x64` 和 `cmake --build build --config Debug` 构建；`ycode_unit` 全部通过（2445 项：比 macOS 少的是只在 POSIX 上跑的 PTY 等）。源码拷过去用 `tests/windows/push.sh`（在 Mac 上打包、`scp`、在那边解开并构建）：排除 `build*`、`tmp`、`sources`、`.git`、`research`、`.worktrees`、`tools/ghostty`、`tools/zig-*`（**不要用 `*/build*` 这种排除**，会漏掉 `ghostty/vt/build_info.h`），并且 **`COPYFILE_DISABLE=1`**：macOS 的 tar 会带上 `._*` 的 AppleDouble 文件，单元测试的 glob 会把 `._main.c` 当源码（2026-12-01 踩过：3039 个，删掉后要重新 `cmake -S . -B build`）。经 ssh 跑的是 cmd：一行里用 `&` 串起来的 `if exist`、`mkdir`、`copy` 不可靠，一条命令一个 ssh。**tar 带着 Mac 上的修改时间**：一个文件在那边上次构建之后改过、但时间早于它的 obj（obj 是用上一份编的）时，MSBuild 不会重编它（12-02 踩过：链接时缺符号、或者跑的还是旧的 exe）；`push.sh` 解开后把上次推送以来改过的文件在那边 `touch` 一遍（记号文件 `tmp/.win-pushed`）。

MSVC 才暴露、Zig 的交叉检查（`tools/check-cross.sh`）查不出来的：

- **源码按系统代码页读**（中文 Windows 是 GBK），UTF-8 的字符串字面量会“常量中有换行符”：CMake 里对 MSVC 加了 `/utf-8`。
- **`small` 是 Windows SDK 的宏**（`rpcndr.h`：`#define small char`），`uv.h` 会带进 `windows.h`：变量不叫 `small`；kit 的 `.small` 选项在 `editor_internal.h` 里 `#undef small`。
- POSIX 的名字：`strtok_r`（`strtok_s`）、`strncasecmp`（`base/util.h` 里映射到 `_strnicmp`）、`S_ISREG`、`getpid`、`gmtime_r`/`timegm`（单元测试，`unit.h`）、`mkdtemp`/`rmdir`/`unistd.h`（单元测试改用 `unit_tmpdir`、`unit_rmtree`、`yb_fs_mkdirs`）、`M_SQRT1_2`；`void *` 的指针运算。
- **libghostty-vt 必须是 `x86_64-windows-msvc` 的**：原来 vendored 的 `-gnu` 版里，Zig 的 `compiler_rt.obj` 让 MSVC 的链接器报 LNK1143（“没有 COMDAT 节的符号”），拿掉它又缺 MinGW 的 `___chkstk_ms`（只能用汇编补，不做）。`-msvc` 目标要 Windows SDK 的头文件，所以**只能在 Windows 上编**：Zig 0.17.1 的 Windows 版和 `tools/ghostty`（不带 `.git`、`.zig-cache`；依赖在 `zig-pkg/` 里，不用联网）拷到 102windev 的 `C:\Users\visionx\ztools`，在那里 `zig build -Demit-lib-vt -Doptimize=ReleaseFast -Dsimd=false -Dtarget=x86_64-windows-msvc`，把 `zig-out/lib/ghostty-vt*.lib` 拷回 `third_party/libghostty-vt/lib/windows-x64/`。它还要 `ntdll`（Zig 的标准库直接调 `NtCreateFile`、`RtlWaitOnAddress`），CMake 里挂在 `ghostty_vt` 这个导入目标上。102windev 自己下载 ziglang.org 的文件会卡住，Zig 是在 Mac 上下载后拷过去的。


## Windows 实机：跑起来以后踩到的（第 7 批线 C 第 2、3 步，2026-12-02）

全量自测在 102windev 上跑起来以后查出来的，都是 Windows 自己的规矩，写新的平台代码时照着做：

- **`rename()` 不覆盖已有的文件**：写文件一律 `yb_fs_rename`（`os/fs.c`，libuv 的，`MoveFileExW(MOVEFILE_REPLACE_EXISTING)`）；`tests/run.sh` 查有没有直接用 `rename()` 的。
- **进程的代码页是 UTF-8**：`packaging/windows/ycode.manifest` 给 ycode 和托盘设 `activeCodePage`（Windows 10 1903 起），`getenv`、`_environ`、`fopen`、CRT 的路径都按 UTF-8。没有它时中文 Windows 是 936，变量里有代码页外的字（`YCODE_PROMPT` 里的韩文）就不是 UTF-8，libuv 的 spawn 整块拒绝（EINVAL），之后所有 agent 都起不来。`os/env.c` 无论如何都用 `GetEnvironmentStringsW` 读、转成 UTF-8。
- **环境变量名不分大小写**（`Path`），`os/env.c` 的比较在 Windows 上不分大小写。
- **detached 的 core 只继承自己的两个句柄**（`daemon_win.c`：`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`，NUL 的输入和日志）：继承全部时它会拿到窗口的标准输出管道，被 bot 的定时任务留着常驻的 core 就一直占着，读窗口输出的人（测试的 `$(...)`）永远等不到结束。它的环境照窗口自己的（`GetEnvironmentStringsW` 加 `YCODE_DATA_DIR`），不然没有 Path、ComSpec、SystemRoot。
- **程序的当前目录删不掉**（rmdir 报 busy）：删 worktree 前先结束它的线程里空闲的 agent（`worktree.c` 的 `del_start`，同休眠的做法，下一条消息再起）。ACP 的 agent 不休眠，它在跑时用户也删不掉那个文件夹。
- **没有信号**：被杀或崩溃的进程只是一个退出码，超过 255 的（崩溃的 NTSTATUS `0xC0000005`…，MSYS 的 sh 被杀是“信号 << 8”，如 2304）在 `proc_win.c` 里当 `YB_RUN_FAILED`，和 POSIX 上被信号结束一样（git 的暂时失败会重试）。
- **绝对路径不只是 `/` 开头**：`C:\…`、`C:/…`、`\\server\…`，统一用 `yb_path_absolute`（Claude 的后台任务输出文件在 Windows 上是 `C:\…`，原来被当成相对路径丢掉）。
- **路径在 ycode 里一律用 `/`**（2026-12-08）：Windows 的 API 和 git 都认 `C:/a/b`，而很多代码按 `/` 拆路径、比前缀。所以从外面进来的路径在入口处转成 `/`（`base/util.c` 的 `yb_path_fwd` / `yb_path_fwd_dup`，其他系统上什么也不做，`\` 是名字里的字）：加项目和移动项目（`core.c` 的 `folder_path`，盘根留成 `C:/`）、从库里读的项目、线程的 worktree 和 worktree 行、资源的 root 键（`yc_root_of`）、家目录和数据目录、`YCODE_WORKTREES_DIR` 和 worktree 位置的设置。agent 报的路径（Claude、Codex 在 Windows 上写 `C:\proj\src\a.c`，盘符大小写不定）用 `yb_path_under(root, path, buf, cap)` 变成相对路径（两种分隔符都认，Windows 上不分大小写，结果用 `/`），判断“是同一个文件夹”用 `yb_path_same`，`file://` 链接用 `yb_file_url`（`file:///C:/a`）。取文件名用 `yb_basename`（两种分隔符），不用 `strrchr(p, '/')` 处理可能来自外面的绝对路径。原来 Windows 的测试全用 `cygpath -m`（`C:/…`），文件夹对话框给的 `C:\…` 没测到；手动用反斜杠跑自测：把 `YCODE_SELFTEST`、`YCODE_DATA_DIR` 等换成 `cygpath -w` 的。
- **ConPTY 会改写输出**：换行一律变成 CRLF（终端收到的字节比程序写的多），从 `ESC[H` 起整屏重画（窗口大小变了时）；Kitty 的图片（APC 序列）过不来。PowerShell 的行编辑器会丢掉提示符出来之前输入的东西，和长的一行同一次读到的回车也会丢。
- **终端的 shell 是 PowerShell**（`pty_win.c`：pwsh，没有就 Windows PowerShell，再没有才 cmd），测试里给终端的命令要按 PowerShell 写（`''` 在单引号里是一个引号）。
- **商店的 Python 占位**：`python3.exe` 在 `WindowsApps` 里常常只是应用商店的别名，没装 Python 时它什么也不检查；lint 的检查器在 Windows 上还试 `python`，跳过 `WindowsApps` 里的。
- **文件的权限位没有意义**：0600 的 `agents.json`、`mcp.json` 在那里靠的是用户配置文件夹的 ACL（只有本人、SYSTEM、管理员），自测只在 POSIX 上查模式。
- **Git for Windows 默认 `core.autocrlf=true`**：测试仓库里用 LF 写的文件全都显示为改过；Windows 上的测试脚本给每个 git（ycode 起的也算）设 `GIT_CONFIG_COUNT` 关掉它。用户自己的仓库照用户的设置。
- **npm 装的 CLI 是 `.cmd` 垫片**（L4，2026-12-02）：`yb_env_which` 只认 `.exe`、`.com`（且只在命令名本身带 `.exe`/`.com` 时才试空后缀，**不匹配无后缀文件**：npm 会在每个 `.cmd` 旁边同时放一个同名的 POSIX `#!/bin/sh` 脚本文档，如 `%APPDATA%\npm\codex`，匹配它会挡住 `.cmd` 解析且 Windows 无法直接执行）；找不到时 `yb_env_command` 读 PATH 上的 `<名字>.cmd`（64 KB 以内），`base/cmdshim.c` 取它最后一行带 `%*` 的、在垫片目录下（`%dp0%` / `%~dp0`）的目标：`.js`/`.cjs`/`.mjs` 用 node 跑（垫片旁边有 `node.exe` 就用它，否则 PATH 上的），`.exe` 直接跑；目标里还有变量、引号、`& | < > ^ !` 或别的扩展名就不启动。agent 的检测和启动（`agents.c`）都走它；**从不经 `cmd.exe`**。有 fuzz target（`fuzz_cmdshim`）。
- **agent 在恢复运行之前进它的 Job**（L5）：libuv 对 detached 的进程本来就挂起创建、放进全局 Job 后再恢复，加了 `uv_win_spawn_job` 让它在恢复前放进我们给的（每个 agent 一个不允许 breakaway 的），原来是 `uv_spawn` 返回后才放，中间启动的子进程会逃出去。同时在 `third_party/libuv/src/win/process.c` 里：`UV_PROCESS_DETACHED | UV_PROCESS_WINDOWS_HIDE` 设了 `CREATE_NO_WINDOW` 时不再同时加 `DETACHED_PROCESS`（两者互斥，`DETACHED_PROCESS` 会让子进程没有任何控制台，导致它再起控制台子进程如 `codex.js` → `codex.exe` 时 Windows 弹出可见黑窗，包括启动时的 catalog 探测和会话里的 agent）。
- **`.cmd` 和 `.bat` 不经 `yb_env_which` 交出去**：它只给 `.exe`、`.com`（直接写了 `x.cmd` 也返回 NULL），要跑 npm 装的东西走 `yb_env_command`。项目自己的 prettier 在 Windows 上是 `node_modules/.bin/prettier.cmd`（`fs/format.c`），全局的同样；格式化器的参数仍按它的名字选（`yc_format_argv`），前面换成 node 和脚本。

### 第二轮实机测试查出来的（2026-12-10 / 11）

写测试和平台代码时照着做：

- **窗口不会大过屏幕**：CUI 的 `WM_GETMINMAXINFO` 只设了最小尺寸，系统按屏幕夹住最大尺寸。102windev 的屏幕是 1024×768，要 1400×900 的窗口实际是 1028×780，所以那台机器上的自测其实都在这个大小下跑。要大窗口的场景先用 `window_clamped` / `asked_window_clamped`（`selftest.c`）判断，夹小了就打 `selftest: window clamped` 并且不判（`run.sh` 记 skip）。
- **MSVC 的 CRT 不认 IANA 时区名**：`TZ=Asia/Shanghai` 会被当成 UTC。测试里时区一律写成 POSIX 形式（`CST-8`），并调用 `unit_tzset`（`tests/unit/unit.h`）。
- **MSVC 没有 `<strings.h>`、`setenv`、`unsetenv`**：`strncasecmp` 用 `base/util.h` 的映射；单元测试用 `unit_setenv` / `unit_unsetenv`。`tools/check-deps.sh` 会查这两条；`tools/check-cross.sh` 用的是 MinGW 的头文件，所以查不出前者。它现在把 `tests/unit` 也编一遍，能查出后者。
- **`system()` 走的是 cmd**：`cd '…'`、`printf`、`mkdir -p`、`rm -rf` 都跑不了。自测里写文件用 `test_put`，删目录用 `test_rm_tree`；要调 git 只用 `git -C "<dir>"`（cmd 和 sh 都认双引号）。
- **junction 读回来是反斜杠**：`uv_fs_readlink` 返回 `C:\…`。和自己拼出来的路径比较时用 `yb_path_same`，或者先 `yb_path_fwd_dup` 再比（`skillinstall.c` 判断“链接指向别处”就是因为这个误报的）。MSYS 的 `ln -s` 实际是复制，测试里建链接用 `link_dir`（junction），文件链接用 `mklink`（需要提权或开发者模式）。
- **MSYS 程序会对参数做通配**：PowerShell 把不带空格的参数原样交给 `printf.exe`，MSYS 运行时会对含 `[`、`?` 的参数做通配，转义序列就丢了。在 PowerShell 里写控制序列用 `[Console]::Write([char]27 + "…")`。
- **ConPTY 自己处理 OSC 2**：它转发标题比转发 OSC 9 晚，所以同一次写入里的通知拿到的是旧标题。conhost 把输入转成 INPUT_RECORD，程序收到的鼠标、方向键不会从 tty 回显出来，测试只能查 ycode 有没有发出去。
- **Windows 的终端里 `pwd` 打的是 `\`**，比对路径时两种分隔符都要认。
- **写盘一律经 `os/fs.h`**（2026-12-13，设计 `docs/design/os/fs.md`）：建文件夹、原子写、改名、删除、删目录树、目录链接只有一种写法，Windows 的规矩写在 `os/fs.c` 一处；`tools/check-deps.sh` 不许在别处直接调 `remove`、`rename`、`mkdir`、`uv_fs_mkdir` / `_rename` / `_unlink` / `_rmdir` / `_symlink` 和以写方式 `fopen`（单平台的文件和测试除外）。102windev 上量到的（`tests/unit/test_fs.c` 打在日志里）：
  - **逐级建文件夹只看最后一级**：`C:` 这一级 mkdir 既不成功也不报“已存在”（`\\server` 也是），中间一级失败就算失败时在 Windows 上永远建不成（12-12 添加账号报“无法创建文件夹 C:\Users\…\.codex-915”）。
  - **libuv 的 `lstat` 把目录联接报成链接**（`S_IFLNK`），所以删树时不会钻进联接；但 C 库的 `remove()` 删不掉联接，原来 `skillinstall.c` 的删树会留下它。`uv_fs_unlink` 能删联接，也会先去掉只读属性再删。
  - **被别的程序开着（不共享删除）的文件**：改名和删除报 `EBUSY`；`os/fs.c` 按 10、20、40、80、160 ms 重试，约 360 ms 后放弃。只在 Windows 上重试。
  - **长路径**：系统没打开 `LongPathsEnabled`（默认，102windev 也是）时，超过 260 字符的路径报 `ENOENT`；`os/fs.c` 把它说成“路径太长”。清单里加了 `longPathAware`，用户打开那项设置后就能用；ycode 不替用户改。
  - **`SHFileOperation` 不认 `/` 的路径**：原来 Windows 的更新下载目录用它删（`selfupdate_win.c`），ycode 的路径都是 `/`，删不掉；改成 `yb_fs_rmtree`。
- **Windows 上没有回收站的地方，`SHFileOperation` 会直接永久删除，还说“完成”**（2026-12-23，102windev，`\\localhost\C$` 下的文件：`FOF_ALLOWUNDO` 照给，返回 0，文件没了，回收站的条数不变）。网络驱动器、大多数 U 盘、回收站关掉或放不下时都是这样。ybase 的 `trash_win.c` 改用 `IFileOperation`，`PreDeleteItem` 的标志里没有 `TSF_DELETE_RECYCLE_IF_POSSIBLE` 就中止，文件留在原处，原因是 `core-trash-no-bin`。
