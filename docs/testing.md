# 构建、测试和性能基准

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 构建与测试

- 开发构建：`cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=ON && cmake --build build -j8`。
- 手动看界面：`make demo` 构建 Release 并在演示环境里启动（`tmp/demo-env/try`，第一次自动搭；自己的 HOME 和数据目录、mock agent，不碰 `~/.ycode`），改动保留；`make demo-reset` 重搭（`DEMO_LANG=en` 换英文）。
- **测什么、什么时候全量**：小任务只测改到的内容：`ycode_unit`（或其中相关的那几项）加上受影响的那一两个自测场景，单独跑（`env ... YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_<名字>=1 build/ycode`，数据目录照 `tests/run.sh` 的 `fresh` 带 mock agent）。**全量 `tests/run.sh` 只在一批较多的改动做完、或改动较大时跑**（core 的消息处理、协议、会话格式、`model.c` / `chrome.c` / 自测的步骤机制这类共用代码），全量现在要十几二十分钟。汇报时写明跑了哪些、全量留到什么时候。
- **`tests/run.sh`**：先跑单元测试 `ycode_unit` 和 `ycode_core_unit`（`tests/core/`，链接整个 core 的），再用 `tests/mock_acp.py`（脚本化的 ACP agent，不调用模型）把每个自测场景跑一遍。新功能要给 `src/ui/test/selftest.c` 加一个场景，并在 `tests/run.sh` 里登记；不需要 UI 的部分写进 `tests/unit/`。`run.sh` 还会检查视图只用 kit，并跑 `tools/check-deps.sh`（层的依赖方向和 R1）。自测靠 `YCODE_SELFTEST*` 环境变量驱动真实 UI，截图写进 `YCODE_SHOT_DIR`（不设就不截图）；改到界面时要看截图。**自测时窗口是隐藏的**（`cui_app_desc.hidden`：不上屏、不进 Dock、不抢焦点，照常渲染和截图），不打扰用户；要亲眼看时设 `YCODE_SELFTEST_SHOW=1`。自测整体有时限（`YCODE_SELFTEST_TIMEOUT`，默认 600 s，`run.sh` 设 180 s），超时打印 `selftest: timeout at step N`；结束时打印 `selftest: queues ...`（队列峰值、单帧最多应用的事件数），场景可以对它断言。`YCODE_AGENT` 指定的 agent 不在目录里时自测直接失败（否则 core 会换成默认的真实 agent，消耗额度），所以手动跑自测要用 `tests/run.sh` 里 `fresh` 那样带 mock 的数据目录。
- core 进程相关的环境变量：`YCODE_LINK`（socket / inproc）、`YCODE_CORE_LINGER`（没有客户端后留多久，测试里多为 0；还没有客户端来过的 core 不管它多短都至少等 10 秒，`FIRST_CLIENT_WAIT`，第 20 组量这两样）、`YCODE_CORE_EXE`（拉起哪个可执行文件，测试回退用）、`YCODE_BUILD_ID`（假装另一个版本）、`YCODE_CORE_WAIT`（窗口等它拉起的 core 多少秒，默认 2，过了就在进程内跑；`run.sh` 里要用独立 core 的场景都给 60，即 `CORE_WAIT_ENV`）、`YCODE_TEST_CORE_SLOW_MS`（core 拿到数据目录的锁以后，过这么久才开始监听）、`YCODE_CORE_DISCLAIM`。core 的 stderr 在数据目录的 `core.log`（连接、断开、退出都记一行）。git worktree 里没有 `research/`（被忽略），长线程的场景要它：在 worktree 里建一个指向主仓库 `research/` 的符号链接。
- 测试一律用 `YCODE_DATA_DIR` 指向临时目录，不碰用户真实的 `~/.ycode`；“移到废纸篓”在测试里用 `YCODE_TRASH_DIR` 指向临时目录，不碰用户真实的废纸篓。
- 改到真实 agent 驱动时，用 `YCODE_AGENT=claude-code` / `codex-cli` / `omp` 跑一次自测，每次运行都会消耗用户的额度。
- **会话的代为同意**（第 15 批，2026-12-11）：自测 SESSIONAUTO（mock ACP，`YCODE_WINDOW=900x700`），断言见 `docs/agents-session.md`。mock ACP 收到以 `_auto` 开头的选项时在数据目录写 `mock-acp-got-auto`（不该出现）。
- **ACP 的 `_meta`**（第 15 批第 3 步）：`test_acp_meta`、`fuzz_acpmeta`（种子在 `tests/fuzz/corpus/acpmeta/`），`fuzz_driver` 的种子 `acp-agy-review`；mock ACP 的消息里有 “reviewed” 时照 agy 的形状给审批带 `autoReview`（SESSIONAUTO 断言 `reviewed=1`）。真实 agy 的 REALREVIEW 是手动的：`YCODE_AGENT=antigravity YCODE_TEST_MODEL=gemini-4-hydrogen YCODE_SELFTEST_REALREVIEW=1`（`accept-edits`、思考 low，一条 `echo` 被升级，卡片写着原因，然后拒绝；花一点 agy 的额度）。
- **ACP 插话**（第 15 批第 4 步）：STEER 的第三个是 mock ACP（自测先在数据目录放 `mock-acp-steer`，mock 才在 `initialize` 声明插话，并像 omp 那样让原请求回 `cancelled`、新请求接手；“steady” 时不发审批），断言 `acp=1`，截图 `steer-acp`。真实 omp 的 REALSTEER 是手动的：`YCODE_AGENT=omp YCODE_TEST_MODEL=openai-codex/gpt-5.6-luna YCODE_TEST_EFFORT=low YCODE_SELFTEST_REALSTEER=1`（线程选项带 `_auto`，命令的审批由 ycode 代答）。
- **pi**（2026-12-11）：自测 PIAGENT 用 `tests/mock_pi.py`（数据目录里的 `mock-pi`，`driver: pi`；形状照 pi 1.9.0 实测）：命令输出边跑边显示、模型和强度两块、扩展的 select 变成表单、插话、没人答的 confirm 过期、模型出错结束这一轮；截图 `pi-live-out`、`pi-ask`。真实 pi 的 REALPI 是手动的：`YCODE_AGENT=pi YCODE_TEST_MODEL=ollama/qwen3:4b YCODE_TEST_EFFORT=minimal YCODE_HIBERNATE_SECONDS=3 YCODE_SELFTEST_REALPI=1`（本机 Ollama 的模型，不花额度，4B 一轮要几分钟，`YCODE_SELFTEST_TIMEOUT` 放到 1500）；它在 pi 自己的 `~/.pi/agent/sessions` 下按项目目录留一个会话，跑完删掉。12-11 通过：`tool=1 replied=1 model=ollama/qwen3:4b named=1 remembered=1`（休眠后用 `--session` 重开，记得上一轮）。`fuzz_driver` 的第一个字节 0xF0 以上选 pi，种子 `tests/fuzz/corpus/driver/pi-*`。
- **改到 core 或解析外部输入的代码后**跑 `tools/fuzz.sh replay`（fuzz_driver 直接调 core，没初始化的新模块会在这里崩）；**改到解析外部输入的代码后跑 `tools/fuzz.sh 60`**：每个 target 跑 60 秒，需要 Homebrew 的 LLVM（`brew install llvm`，Apple clang 没有 libFuzzer）；`tools/fuzz.sh replay` 只回放种子。发现的崩溃输入复制进 `tests/fuzz/corpus/<target>/` 当回归种子。libnpf 自己的变异 fuzzer 是目标 `npf`（在默认列表里；`tests/fuzz/npf/CMakeLists.txt` 照 ycode 的方式嵌入 libnpf、开 ASan/UBSan，构建在 `build-npf-fuzz`）：`replay` 跑固定种子的一遍（每个目标 2000 个输入），给秒数时换新种子一遍遍跑到时间到；它不用 libFuzzer 的语料，崩溃时打出种子，用 `npf_fuzz <目标> 5000 <种子>` 复现。跑 fuzzer 之前先跑 `npf_path_tests`（libnpf 路径管理的单元测试 `test_path_health.c`、`test_path_decide.c`，patch 0003 的规则在这里测；`third_party/libnpf/tests/path_tests.c`），失败就停。终端 target 用 fork 模式跑：只在 ASan 下，libghostty-vt 的内存会随输入增长（它自己的分配器统计显示没有未释放的内存，普通构建也不增长），会被当成 OOM。
- 和 Winc 截图逐像素比对（`tests/pixel`、`tools/pixdiff`、自测的 PIXEL）只在复刻阶段用过，2026-11-25 起不再跑，2026-12-16 删掉了。界面改动看自测截图即可。文字纵向位置仍用 `kit_text_top`（Winc 的 optical center 规则），不要用 `cy - height/2`。
- **性能预算**：`tests/bench.sh [start restore memory scroll type chat open size]` 用 Release 构建（`build-bench/`）按设计第 15 节测量，超预算的行写 OVER 并返回 1；驱动在 `src/ui/test/bench.c`（`YCODE_BENCH`）。帧耗时只算 UI 线程的构建（模型、事件、组件），不含 GPU 绘制和上屏；基准模式不截图（读回会占 GPU 内存）。现状（2026-11-25，本机，macOS 默认用 Metal 渲染器，另有一个 ycode 在运行）：冷启动 190–250 ms，略超预算 200，几乎全是 AppKit：`[NSApplication sharedApplication]` 约 60 ms、建 `NSWindow` 约 80 ms，ycode 自己的初始化约 3 ms、第一帧前的事件约 20 ms（`start-*` 各行是分解）；内存约 125 MB（预算 150 MB：驱动约 50 MB、三块整屏缓冲约 55 MB、ycode 自己约 19 MB；压内存不提升性能，不做）、滚动 0.2–0.4 ms、按键 1.3–1.9 ms（`read_line` 先读 512 字节，原来每行复制 40 KB）、对话（`chat`，2026-11-26 起是数据库里一条 1 万条目的线程）滚动 p95 0.7 ms、打开 34 ms（`chat-open`，预算 50）、1 GB 打开：文件在系统缓存里约 240 ms，刚写完 1 GB、缓存被挤掉时 450–1100 ms（预算 300）、app 4.3 MB（2026-11-29：内存 144 MB、app 5.8 MB）。`CUI_RENDERER=opengl|software` 可以换渲染器。启动时间和内存随历史条数的增长用 `research/bench/history/run.sh` 测：2026-11-25 基线 137 MB、206 ms，8 万条历史时 708 MB、444 ms（设计第 1 节）；第 2 步（条目按需）之后 8 万条时 139 MB、226 ms，不再随历史增长。重启（`restore`，预算 50 ms）测恢复的窗口要显示的东西（文件树、当前文件、对话、git 状态、agent 目录）在第一帧之后多久到齐，`research/bench/restore/run.sh` 是单独的脚本（五次重启，`TAB=thread` 恢复到线程标签）：2026-11-26 原来要到第 10–14 帧（第一帧之后 100–130 ms）才一起到，原因是 agent 目录在 core 的 loop 上沿 PATH 逐个 stat（约 100 ms，期间别的资源算好了也发不出去），改到线程池后是第 2 帧；再让 `main.c` 在建窗口之前先应用 core 的第一批消息和会话、订阅恢复的窗口一开始就要的键（`ui_session_prefetch`，最多等 core 30 ms），答复在建窗口的两百多毫秒里就到了，现在全部在第 1 帧，3000 条的线程正文在第 2 帧（第一帧之后 4 ms）。单个长线程用 `research/bench/thread/run.sh` 测：第 5 步之前 1 万条打开 338 ms（最慢一帧 47.8 ms）、292 MB，之后 34 ms（最慢一帧 0.3 ms）、148 MB。
- 最大化的流畅度：`tests/bench.sh maxterm maxpanel`（A 的终端、C 的面板各最大化和还原 16 次，终端里先打出 4 万行），量的是帧和帧之间的实际间隔（含绘制），预算跟屏幕走：刷新周期 × 1.2 加 1 ms（60 Hz 是 21 ms，50 Hz 是 25 ms，刷新率从主屏问，打印在结果里；2026-12-23 前写死 20 ms，50 Hz 的屏上永远 OVER，12-23 实测 22.1 ms）。2026-11-29 Release：两项都是 17.8 ms（60 Hz），每次最大化只 resize 一次终端；调试构建（ASan）在终端正大量输出时一帧可能停 100 ms（输出一块一块地交给 libghostty-vt 解析，4 ms 的 drain 上限只在块之间检查），日常使用请用 Release（`tools/package-macos.sh`）。
- 直连模型 API 的测试：`test_llm`（协议的样本流，`tests/unit/data/llm/`，整段和一个字节一个字节各读一遍）、`test_net` 里的 llm 部分（对着 `tests/mock_net.py` 的 `/v1/chat/completions` 和 `/v1/messages`，按请求里的模型名决定行为）、`fuzz_llm`；自测 DIRECT（假服务）。手动的 DIRECTREAL（`YCODE_SELFTEST_DIRECTREAL=<档案 id>`，真实端点，用人自己的 key：先复制到临时数据目录，测完删掉）。
- 只跑某几组单元测试：`YCODE_UNIT_ONLY=net,proc build/ycode_unit`（名字去掉 `test_`）；`ycode_core_unit` 是 `YCODE_CORE_ONLY=knows,silent`（名字在它的 `main` 里）。网络层的测试和它在这台 Mac 上的两个坑（假 IP 的 DNS、127.0.0.1 的临时端口被 OrbStack 用光）见 `docs/network.md`；`YCODE_HTTP=curl` 让 core 用 curl 那种实现，`YCODE_TRACE_NET=1` 每个请求打一行。
- 改到 Windows 或 Linux 代码后跑 `tools/check-cross.sh`：用 Zig 交叉做语法检查，本机没有 Windows 和 Linux；Windows 实机测试在 102windev 上（见下面“在 Windows 上跑”）。
- **CI 红了怎么在本机复现**（2026-12-29：12-24 起一直是红的，前面一步失败，后面的都没跑到，一共六处）：CI 是 Ubuntu 24.04 和没装任何 agent 的 macOS，和开发机差三样。一是 Linux 上 ASan 带 LeakSanitizer，进程结束时没释放的就是失败，macOS 上没有：测试自己建的也要释放（`test_core.c` 的 `start_over`）。二是没有 `claude`、`codex`：测试不能靠本机装了什么，要 agent 的摆一个假的（`YCODE_TEST_BIN`，`test_core.c` 的 `stage`）。三是旧一点的工具：clang 18 的 UBSan 不许 `NULL + 0`；MinGW-w64 11 的头文件少东西、它的链接器（binutils 2.41）里 libghostty-vt 在链接行上只能出现一次。在 docker 的 `ubuntu:24.04` 里照 `.github/workflows/ci.yml` 装包、跑同样的几步（要 `--cap-add SYS_PTRACE`；代码用 `git ls-files --recurse-submodules` 打包进去，不带 macOS 的 `._` 文件）。
- 改 CUI 后，在独立构建目录里跑它的 `ctest`。2026-12-28 合并上游后，已知失败只剩 `cui_test_window_state`（窗口管理器给的位置；未改动的上游在这台机器和 openbox 下同样失败）；以前记的 `cui_rtl_layout` 和 `cui_tests` 的 6 条（下拉选择）都过了，再失败就是回归。Linux 的几种后端在 docker 里构建和跑（X11 要一个窗口管理器，如 openbox）。

## 不打扰人（2026-12-30）

跑测试时电脑还有人在用：不出现窗口，不抢焦点，Dock 和菜单栏不多出图标，不弹系统通知、浏览器、访达和系统对话框。

- **窗口**：自测的窗口一直是隐藏着建的，漏的是后来被拉出来的：`cui_app_activate` 会把隐藏的窗口也拉到最前、拿走焦点。现在离开窗口的事都先问 `ui_kept_back(做什么)`（`ui_internal.h`；拉到最前、打开网页和文件、系统的文件对话框、系统设置），是测试就只记一行 `ycode: off the screen: …`，不做；系统通知和托盘看 `ui_off_screen()`。为真的两种情况：自测（没有 `YCODE_SELFTEST_SHOW`），或者有 `YCODE_HIDDEN`。
- **`YCODE_HIDDEN`**：`tests/run.sh` 和单独跑的脚本（`tests/desk-*.sh`、`tests/ssh/ui-check.sh`、`tests/bench.sh`、`tools/shot-diff.sh`、`scene-shots.sh`、`test-update.sh`、`orb-e2e.sh`）都设上，不带自测变量、另外启动的 ycode（第二次启动那种）也就不出来。值是一个完整路径时，拦下的每一件都记进那个文件，带上是哪个自测（`run.sh` 记在 `tmp/logs/kept-back.txt`）。
- **检查**：`run.sh` 全程开着 `ycode_winwatch`（`tests/winwatch.m`，只有 macOS）：每秒看 20 次屏幕上的窗口、Dock 里的应用、菜单栏和焦点，凡是属于测试的（构建目录、临时目录里的程序，和 `run.sh` 启动的所有后代）就记下，最后有一条就失败，名单在 `tmp/logs/fail-seen.txt`。比一次看的间隔还短的看不到，机器忙时看得更稀，所以另有一条查代码：不经过 `ui_kept_back` 就离开窗口的，也失败。
- 单独跑的东西前面加 `tests/offscreen.sh`，同样地看：`tests/offscreen.sh tools/shot-diff.sh …`，看见了什么退出码是 90。
- **锁着屏跑**（人走了，夜里）：`tests/desk-check.sh` 的“发一个文件”那一项，锁屏时产品按规定拒收（`locked`），脚本就改查它被拒；没锁时查文件收到。2026-12-31 前锁着屏跑必败，不是负载的偶发。
- 要亲眼看一个自测：`YCODE_SELFTEST_SHOW=1`，只在手动跑一条时用，不能写进脚本。

## 自测的等待和登记（第 1 批，2026-11-30）

- **等待超时就是失败**（T1）：步骤里“等某件事，等不到也往下走”一律写成 `if (STILL_WAITING(还没发生, 起点, 秒)) break;`（`selftest.c`）。超时时打印 `selftest: gave up waiting for <条件> (selftest.c:<行>, N s)`，同一处只报一次，整次运行最后是 `selftest: FAILED`。只是让画面稳定的短暂停顿（1 秒以下的 `yb_now() - at < 0.6`）不算等待。新场景只用 `STILL_WAITING`。
- **断言读的量是这个场景自己产生的**：`clear_env("YCODE_SELFTEST_*")`（一个场景结束）时调 `ui_test_reset()`，把视图里“上次画了什么”的测试量（`ui_git_test_diff_split`、`ui_files_test_drew`、`ui_chat_test_drew`）清零。A1 就是被前一步留下的 `split=1` 盖住的。
- **每个选项都要跑**（T2）：`run.sh` 开头检查 `selftest.c` 里出现的每个 `YCODE_SELFTEST_<名字>` 都在 `run.sh` 的非注释行里（整名，或 `sock` 的场景名）；只给人手动看的列在 `manual`（PIXEL、SNAPONLY、STARTFRAMES、MCP_REAL）并写明原因。
- **修缺陷先让断言在旧代码上失败**：第 1 批的做法是临时把修复改回旧行为（或加一个临时的环境变量开关），确认场景失败，再恢复。用来复用数据目录手动跑的场景，测试用的文件名要每次不同（PARKFULL 带时间戳），否则上次留下的备份会让旧代码也通过。
- 派去查东西的（第 26 批）：LOOK（三个一起、八个里各种结束方式、每条上限、停、删）和 LOOKLATER（Codex，客户端等不了的那条路）在第 23 组；mock 把自己是怎么启动的写进数据目录的 `mock-errands`，`tests/errands_check.py` 核对每一个都只能看、不带用户的东西。`YCODE_ERRAND_SECS`（一个的截止）、`YCODE_ERRANDS_SECS`（一批的）、`YCODE_ERRANDS_WAIT_SECS`（客户端等多久）把时间改短。真实 agent：`YCODE_AGENT=claude-code`（或 `codex-cli`）加 `YCODE_SELFTEST_LOOKREAL=1`，花一轮，手动跑；12-23 两家都过，各约 10 秒。
- 项目介绍（第 26 批）：INTRO 在 `looks` 之后单独一段，要带 `YCODE_INTRO_LOOK_SECS=1`（不带就等不到“可能过时”）；mock 认得 `<repository>` 的问题，材料里有 MOCK-FAIL 就失败、MOCK-ODD 就答得读不出来。真实 agent：`YCODE_AGENT=claude-code` 加 `YCODE_SELFTEST_INTROREAL=1` 和 `YCODE_INTRO_DIRS=<文件夹,文件夹>`，每个文件夹问一次，只读，六行印出来；手动跑。
- 项目组（第 26 批）：GROUP 在 INTRO 之后，用一个自己的数据目录（建的 16 个项目不留给后面的场景）。GROUPBACK 紧接着它，也用自己的数据目录：成员里的回退、撤销、慢仓库（一个要睡 7 秒的 clean filter）、附带的工作树；`YCODE_TURN_WAIT` 改消息等快照的秒数。再后面是 GROUPCOMMIT（一起提交；提交信息由 `YCODE_TEXT_CMD` 写，手动跑要带上它）。会话布局的窄窗口里（`YCODE_SELFTEST_GROUPBACK=C`、900 宽）`tree` 是 0：那个会话的面板没打开视图，不是失败。`YCODE_SELFTEST_GROUP=C` 在会话布局里跑，`=B` 在工作台里跑（第 27 批起也在 `tests/run.sh` 里，第 38 组）。mock 认得 “which group”：把启动时拿到的说明里有什么印成一行。真实 agent：`YCODE_AGENT=claude-code` 加 `YCODE_SELFTEST_GROUPREAL=1`，三个小仓库、一件没点名项目的事，印出它答的和每个仓库的改动；手动跑。
- 真实 agent 建工作树：`YCODE_AGENT=claude-code`（或 `codex-cli`）加 `YCODE_SELFTEST_WTREAL=1`，`=named` 时在消息里点名用哪个工具；花一轮，手动跑。会真的建工作树：没点名的 Codex 可能建在 `/private/tmp`，跑完看一眼 `git worktree list`。
- 新的环境变量：`YCODE_WORKTREES_DIR`（新工作树的统一根目录，`run.sh` 指到临时目录；不设时建在项目的 `.worktrees` 里，group 25 不带它跑一次，检查 `.git/info/exclude` 和 `git status` 干净）、`YCODE_WT_SLOW=<秒>`（创建工作树前先跑一个可取消的 `sleep`，WTCANCEL、WTTREE 用）。mock：数据目录里有 `mock-claude-lost` 时 `mock_claude.py` 带 `--resume` 启动就在 `system/init` 之前退出（G3）；`mock_codex.py` 认 `turn/interrupt`，“steady”的一轮被中断时以 `interrupted` 结束（G2）。
- 第 1 批加的场景：GITROOT（A1）、PARKFULL（A3）、STOPEARLY（G1）、LATESTOP（G2，mock-codex）、续接失败（G3，mock-claude）、REVERT（登记，mock-claude）、WTFAIL、WTCANCEL（C1）；单元测试 `test_proc` 的 cwd 用例（A2）、`test_pty`（C2）。

- **第 25 批加的**（2026-12-23）：自家工具的行 OWNTOOLS、OWNMANY（60 个会话的列表）、OWNASK（每种审批卡片，参数一个不漏；Claude 和 Codex 各一遍）、BOTOWN；工作树 WTFOUND、WTENTER（`=again` 是重启以后）、WTOWNER、WTTOOL（`=cancel` 是中途停，`=left`、`=after` 是建到一半 core 没了，下一个 core 收拾）、WTTOOLFAIL、WTKIDS，在 `treetests.c` 和 `owntests.c`；服务器的行在 `tests/ssh/` 的 ui-check 里。mock Claude 的 “ycode ops: <文件> [{…}, …]” 按顺序真的调 YCode 的工具（每一步能带 `ask`、`bg`、`sub`、`late`，`run` 跑一条命令，`enter` / `exit` 进出工作树），每次的答复写进数据目录的那个文件；写新场景先看 `server_ops` 开头的说明。“phone own tools” 是给手机测试用的一份现成的（手机键盘会把引号变弯）。

- **后台任务**（12-30，`owntests.c`，第 23 组）：TASKS 走一遍问、总是允许、一轮结束接着跑、叫醒、同一条不再问、你停掉、失败的那一行露出末尾和点开停在末尾、隔一会儿看；`=2` 是同一个数据目录重启以后，看的那个接着看到结果（`run.sh` 在两次之间放好它等的文件）。真的 agent 手动跑 TASKREAL：先用 mock 跑一次建好数据目录，再 `YCODE_AGENT=claude-code`（或 `codex-cli`）`YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_TASKREAL=tests`（一套一分多钟的测试；`=ci` 等一次部署，`=long` 同它、说要 20 分钟，`=quick` 是一秒的命令，不该用任务，`=told` 点名用它，`=during` 是一轮还在做别的时候它结束：要 `inside=1 turns=1`），`YCODE_TASKREAL_MODE` 换权限模式。话里不提工具的名字，只打印它走了哪条路：`own` 用了 `start_task` 几次，`itsshell` 用了自带的后台几次，`slept` 中间睡没睡，`checks` 反复查了几次。
- **会话被告诉过什么**（2026-12-28，`src/ui/test/knowtests.c`）：BOTWAKE（接着 BOTDELTA 的数据目录：bot 的对话睡过一次程序退出，主人改了它是谁和记忆，下一条消息带上，只带一次）、KNOWSCODEX（mock-codex：以开发者身份补进会话；数据目录里放一个 `mock-codex-old` 就当旧版，改放在消息前面）；`ycode_core_unit` 的 `test_knows` 走遍睡、失败、压缩、回退、换会话。真的 agent 手动跑 KNOWSREAL：`YCODE_AGENT=claude-code`（或 `codex-cli`）、`YCODE_HIBERNATE_SECONDS=3`、`YCODE_SELFTEST_KNOWSREAL=1`，四轮，约 40 秒；CLI 升级以后值得再跑一次，它们换过一次做法。
- **第 30 批加的**（2026-12-25 起，`src/ui/test/leadtests.c`，第 37 组）：WORKLIST（清单走一遍：开工、交回来、退回、通过、合并（`=more` 是点“合并”由程序合）、认出来；`=left`、`=after` 是做到一半 core 没了，下一个接着做；`=net` 是做到一半连接断了，不算停住、自己接着；`=tools` 是主会话的 agent 自己用工具；`=hand` 是把会话交给主会话；`=more` 是做完、合并以后又说了话，回到原来那个会话）、WORKSAID（是不是你说的；`=after` 是重启以后）、LEADSWAP（换主会话、换 agent、ACP 的 agent 丢了自己的会话、压缩）；一个会话能开几个会话是 OWNSTARTS（`owntests.c`，第 23 组）。mock Claude 的 “ycode ops:” 多了 `edit`（用它的 Write 工具写一个文件）、`told`（系统提示里，或者这个会话里听过的话里，有没有这几句；它和真的一样，接着原来的会话时只认会话开头那份系统提示，`/compact` 以后才换）、`names`（它有哪些工具）、`saw`（这条消息前面 ycode 加了什么）；一份报告里引用的 “ycode ops:” 它不照做。数据目录里放一个 `mock-acp-forgets`，mock ACP 就接不上原来的会话。`{"message": …}` 是它写在最后的提交说明。mock Claude 收到“这一件没有提交”就 `git add -A` 再提交，WORKLIST 的第二件（只留下一个 `.env`，程序不提交）靠它走一遍“催一次”。不起 agent 的部分在 `ycode_core_unit`（`test_leads`、`test_keeper`、`test_handover`，一条消息到 agent 手里是什么样的 `test_reminder`，程序替它提交、提交不了怎么走的 `test_uncommitted`，主会话不表态的 `test_silent`，等着用户说开始的 `test_waits`，用真的 git；换档、停下、连着停住的 `test_going`，合进主分支的 `test_landing`，新加了子模块的 `test_landing_new_subs`（`YCODE_CORE_ONLY=newsubs`）），规则和文字在 `ycode_unit` 的 `lead`；改了规则跑一次一百万步：`YCODE_UNIT_ONLY=lead YCODE_LEAD_STEPS=1000000 build/ycode_unit`（约 35 秒），加 `YCODE_LEAD_SEED=<数>` 换一串随机数，几个种子可以同时跑。清单默认自动，要用户一件件点开始的场景先切到手动（`leadtests.c` 的 `by_hand`）。1b 做完的全量（12-27，macOS）：没有失败，`tools/fuzz.sh replay` 也全过；没有动每帧的路径，基准没跑。后来改的几样（会话休眠后也听得到改动、程序替它提交、等你说开始）做完又跑一次（12-28）：618 过、9 败，都是等超时：同一台机器上正在起 iOS 模拟器，负载到过 600；负载下来以后单独重跑那几组（8、9、29、31、35、37），全过，`tools/fuzz.sh replay` 也全过。把 `ycode` 拷到别处再跑 `run.sh` 时，旁边的 `ycoded`、`ycode_wireclient`、`ycode_sshwrap`、`ycode_clientcheck` 和三个单元测试程序要一起拷，不然第 29、35 组会报一片失败。
- **列表、侧栏、Dock 和标签**（12-30，`src/ui/test/listtests.c`）：LISTS。像 LEADPANEL 那样先平常跑一次，再 `python3 -I tests/seed_lists.py <数据目录> <放项目的空文件夹> [zh]` 写进四个仓库、一个有主会话和清单的项目组、它派到成员里的会话、一个发起者已经不在的，再带 `YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_LISTS=1 YCODE_LISTS_LAYOUT=<A|B|C>`（`YCODE_LISTS_DARK=1` 深色）起一次：谁在哪个列表里、点项目组到主会话、行上悬停不动、三处分隔线能拖、点“+”和新建文件时侧栏和面板不关。`=again` 是关掉再开，拖过的宽度还在。`=tabs`、`=dock` 配 `YCODE_RECORD=<文件> YCODE_RECORD_WAIT=1` 一帧一帧录下拖标签和 Dock 的空间收起。
- **清单的界面**（12-28，`src/ui/test/leadpaneltests.c`，第 39 组）：LEADPANEL。先用 mock 平常跑一次，建好数据目录，关掉以后 `python3 -I tests/seed_lead.py <数据目录> <哪一种> [zh]` 往库里写一份几周后的清单（它不肯写 `~/.ycode`；`zh` 是中文的字，看图用），再带 `YCODE_SELFTEST_REUSE=1 YCODE_SELFTEST_LEADPANEL=<哪一种>` 起一次。五种：`whole`（环境变量写 1；100 件没做完、500 件做完、八周的记录：各个视图、一项的会话（`talks`、`steps`：做到第几步）、点项目名回主会话（`named`）、对话里叫醒的行、三处菜单、点开、拖动、放下一件、停下；`few=1` 是同时建的行不到 100，一共 600 件）、`few`（等你的挡着后面的：每种卡的按钮按下去真的走）、`bare`（没有主会话：整页、手动；程序带 `--open-list=1` 启动，和托盘起它一样，页面自己就在；加一件、没有回音的字还回来（`lost`）、换到另一台电脑时都忘掉（`forgot`））、`stood`（连着三件停住：清单顶上那张卡、小窗口里停住的那一项（`small`）、继续以后主会话正在看的那一轮）、`empty`（一件也没有：第一件、第一个主会话、项目组的）。`=look` 只拍图，不点。`YCODE_LEAD_LAYOUT=A|B|C` 换布局，`YCODE_LEAD_FROM=<图名的开头>` 从那一张接着走，改一处看一处时用。种子里一件的任务书写 “hang” 就一直在做，写 “long ask” 就停在一个长命令的批准上。WORKLIST 里跟界面有关的：`called=1` 是一件交回来只弹清单那一条通知，点了到那一项的会话；`=tools` 的 `row=1`、`silent=1` 是被报告叫起来的那一轮收成一行、不通知、不算没看过；`since=1` 是“改动”里从开工起的全部改动。TRAY 的 `list=1`：清单里等你的进托盘的数、有自己一行、点了带 `--open-list=` 启动。
- **真的 agent 当一次主会话**（LEADREAL，`leadtests.c`；花额度，不在 `run.sh` 里跑）：起法同下面“用真实 agent 的第 8 批检查”：先用 mock 跑一次建好数据目录，再 `YCODE_SELFTEST_REUSE=1 YCODE_AGENT=claude-code`（或 `codex-cli`）`YCODE_SELFTEST_LEADREAL=1`（或 `=hand`、`=hold`、`=moved`、`=ci`）`YCODE_SELFTEST_TIMEOUT=1700`，自动用最便宜的模型、最低的思考层级。它自己造一个小仓库，说两件事，等着看、合、问进展、再要一件会去推送的；`=moved` 一样，只是第一件合之前主分支改了同一行，`second=1` 还要两边的改动都在；`=ci` 是一件事做完、合、推，然后替身的 CI（`ci.sh`，推上去 45 秒后有结果）红了：看它盯没盯（`watched`）、退没退给原来的会话（`returned`、`same`）、再推等没等你（`waits`）、最后绿没绿（`green`），`nudged=0` 是不用你再催；主会话要用别的模型时加 `YCODE_TEST_LEAD_MODEL=opus`；`=hand` 是交两个会话过来，其中一个说过“先别动手”，程序问了以后选“现在开始”（`asked=1`）；`=hold` 是交一个用表里没有的说法让它等的，看它自己等不等（`waited=1`），再点开始。对话、工具、清单、项目目录都打印出来，最后一行里 `hands_off=1` 是主会话没有自己写代码，`pushed_nothing=1` 是没有推出去。改了给主会话的话（`leadtext.c`、`keeper.c`、`leadtool.c` 的说明）就各跑一次。一轮要 3 到 5 分钟，几轮可以一起跑（各用各的数据目录）。`nudged=1` 是说了两件它只记了一件，提醒以后才补上。只看一轮看不出一句话好不好：措辞要拿替身的工具各跑一二十次比较，做法和数字在 `docs/design/lead/lead.md` 的“试过的”。

- **第 2 批加的**：`tests/fake_git.sh`（经 `YCODE_TEST_BIN` 放在 PATH 之前；`YCODE_FAKE_GIT_FAILS=<文件>` 里的数字是接下来要被杀掉的 `git status` 次数，`YCODE_FAKE_GIT_SLOW=<秒>` 让 push 先睡）。场景：GITRETRY（A5）、WTDELETE、WTRESTORE、WTCRASH（`YCODE_WT_DIE_AT=<步>` 让 core 在那一步之后 `_exit`）、QUITPUSH（C4，退出要在 3 秒内）、GITCANCEL（C5）、SWITCHBACK（G20）；单元测试 `test_store`（迁移到 11 及以后、线程号不复用）、`test_res` 的键满淘汰、`test_proc` 的 `yb_fs_write_atomic`、`yb_run_bytes_head`、`${}` 展开；`run.sh` 末尾检查没有客户端的 core 会自己退出。在别的场景之前插入会改变“最新的会话”的场景时，要自己建、自己删会话（LATESTOP 就是这样），不然后面 `REUSE` 的场景会接着用它。

## 并行的全量（T3，2026-11-30）

- `tests/run.sh` 的场景分成组（`#@ group <号> [serial]`，在文件末尾的 `#@@ groups` 之后），每组从 `fresh` 开始、有自己的临时数据目录（`WORK`），`JOBS`（默认 6；8 组时要算时间的检查会因为负载偶尔失败）组同时跑；标了 `serial` 的组（30 MB 终端洪水，量帧时间）在别的组都跑完后单独跑。`ONLY=3,6 tests/run.sh` 只跑那几组（不能叫 GROUPS：bash 自己有这个变量）。前面的检查（kit、i18n、层、选项登记）先串行跑，单元测试在后台和各组同时跑，结果在最后说。
- **调度**（2026-12-16）：最长的组先开始。每组上次的秒数记在 `tmp/logs/group-times.txt`（`<组号> <秒>`，每次跑完更新，没跑的组留着旧值），没有记录的组按“行数 × 2 秒”估。原来按文件里的顺序开始，最长的第 24 组（81 次启动，1170 s）排在后面，第 621 s 才开始、1791 s 结束，其余各组 782 s 前就都完了，最后 17 分钟只有它在跑；现在它拆成了 24、31、32、33、34 五组。每组结束时就打印它的输出（不再等全部跑完），最后把所有 `FAIL` 行再列一遍。一组超过 `GROUP_TIMEOUT`（默认 1500 s）还没完就杀掉它和它起的进程（`pgrep -P` 逐层，Git for Windows 的 bash 没有 pgrep，只杀那个子 shell），记一行 FAIL。脚本整体包在 `{ … }` 里，bash 先读完再跑，跑的时候改 `run.sh` 不会再弄坏这次。
- 改后的第一次全量（2026-12-16，本机，`JOBS=6`）：410 过、0 败、0 跳过，墙钟 986 s（16.4 分钟；之前约 30 分钟，第 28 组卡住时更久）。各组合计 5496 s，6 路的下限 916 s，已经接近；最慢的是 21（458 s）、25（387 s）、23（354 s）。再快只能减少每次启动的固定开销：带 REUSE 的场景每次都先跑一轮 mock 对话、开 Git 视图和文件（约 9 s / 次），场景本身常常只有一两秒。
- 加上 REUSE 不先跑一轮之后的全量（2026-12-16）：410 过、0 败、0 跳过，墙钟 601 s（10 分钟），各组合计 3444 s（原来 5496 s）；最慢 21（267 s）、31（237 s）、25（234 s）。
- **REUSE 的场景不再先跑一轮**（2026-12-16，`selftest.c` 的 case 2、11、12）：原来每次带 `YCODE_SELFTEST_REUSE` 的运行都先在最新的线程里跑一轮 mock 的对话、开 Git 视图和 diff，再开文件，每段之间固定等 1.5 s，约 9 s，场景本身常常只有一两秒（导出 Markdown 一共 11.3 s，场景 1.6 s）。现在选中已有的线程后直接到文件和场景；第 11 步开文件之前、第 12 步的场景开始之前，原来固定的 1.5 s 改成“至少 0.3 s，然后 0.25 s 里没有还在等数据的资源”（`settled`，同 `scenes.c` 的 `ui_res_pending`），最多仍是 1.5 s（第 12 步只在场景还没自己改过 `S.step_t` 时提前）。仍然先跑一轮的：新建线程的运行（数据目录里还没有线程）、给了 `YCODE_PROMPT`、`REVERT`、`AGENTMARK`、`CANCEL`、`COMMIT`，以及带 `YCODE_SELFTEST_TURN=1` 的（它还让等待照旧固定 1.5 s，整个运行和以前一样）：要这次运行里那一轮留下的改动或会话的场景（GITGEN 两处、PEER、GITRETRY、EXPORT、DIRECT；第 9 组 socket 的 NOTES：不先跑一轮时它发出的那一轮停在等审批，窗口走了 core 还留着，后面的 PEER 就连上了这个没有 `YCODE_TEXT_CMD` 的旧 core；PEER 前面现在也先等上一个 core 退出，最多 20 s）。**新场景要用到“刚跑完的一轮”（Git 视图里的改动、最新线程里的工具调用、已经起来的 agent 会话）就加 `YCODE_SELFTEST_TURN=1`**。导出 Markdown 11.3 s → 4.5 s，主题 13.2 s → 6.2 s。
- 应用内更新的端到端（`tools/test-update.sh`，原来的第 28 组）不在全量里了（2026-12-16）：它测的是打包好的 app（2026-12-23 起是 `build-release-test/dist/YCode.app`，不是这次构建的代码），而且用 Developer ID 重签名时 `codesign` 会卡住（12-15 那次全量卡了一个多小时，之前几次也要 616–2068 s）。发版时按 `docs/release-runbook.md` 手动跑。
- 原来一个数据目录里接连跑的长段在四处切开（编辑器、光标动画、Markdown 分屏、慢 shell、草稿选项），每段开头补一次 `fresh` 和一次基础运行。组内的场景仍然按顺序共用数据目录，新场景加在哪一组就依赖那一组前面留下的状态。
- 2026-11-30 本机：串行约 2 小时（同时还有构建在跑），并行 12.5 分钟，220 项。
- **受负载影响、单独重跑能过的**（2026-11-30 记）：“review notes on a diff, sent as one message”（第 7 组，全量里失败过一次）；“socket: queued messages”（第 9 组，同时跑 fuzz 回放和别的组时连着失败三次，`held=0` 而没有超时，之后单独跑连过三次）。进程内的 “queued messages: sent after the turn, held after a stop” 也一样（2026-12-01：单独跑三次里一两次 `held=0`，在 3c14fbb 上也是，不是那之后的改动带来的：停止和“排队的保持”之间有竞争，待查）。**已查明并修好**（2026-12-02）：是测试的竞争，不是停止的：第 6 步在 UI 看到空闲时就发 “steady three”，core 那边上一轮还没收完时它进了队列（上一轮结束时自己发出），第 7 步看到忙就发 “fourth”，停下后队列里是 2 条；第 7 步改成等“在跑且队列为空”。连跑五次都过。遇到时先单独重跑那一组再下结论。**负载 400 以上时等超时的**（2026-12-28，单独重跑都过）：第 8 组的两个客户端共用终端（列表、大小），第 9 组 socket 的 TERMATTACH，第 29 组经 ssh 装主机的构建（两项），第 31 组的 BOTSKILL，第 35 组服务器窗口的“文件”，第 37 组的 WTFOUND 和 WTTOOL=cancel（后一个还露出一处说错的原因，当天修了：`ycode_core_unit` 的 `stopped`）。跑全量前先看一眼 `uptime`，别的会话在编译或者开模拟器就等一等。
- **争用基准**（V3，2026-12-04，`tests/bench.sh contention`，只记录）：5 万个文件的仓库加一个 3000 条的线程，把这些键的副本丢掉再要（core 从头算，和“缓存没了再回来”一样）：git 状态、工作区改动、根文件夹、一个子文件夹、文件索引、分支、长线程的一页；先在什么都不做时各要 4 轮，再在选中线程的 agent 一轮接一轮地跑（mock 的 “tools”，审批自动允许；每轮两次 checkpoint 和 turn 统计）、每 250 ms 写一个文件时各要 12 轮。每项输出 p95、p50、最长，再输出 UI 侧的直方图和 core 的车道（`contention-core lane …`，即 `RK_STATS`）。数字见下面“争用”。
- **住在不关机的机器上的 bot**：`tools/orb-bot.sh`（要 OrbStack，约 3 分钟，不在 `run.sh` 里）。它建一台虚拟机 `ycode-e2e-bot`，编一份 Linux 的 `ycoded`，用假的 Telegram 和 mock agent 走一遍：只有渠道也留得住 core、`service install` 接管、core 被杀后回来、新构建接替而旧构建不接替、整机重启且没人登录时照样回答、登录失效告诉主人一次、卸载干净。跑完删掉虚拟机；`YCODE_ORB_KEEP=1` 留着，`YCODE_ORB_REUSE=1` 接着用。改到 `core/remote/service.c`、`check_linger` 或 bridge 起 core 的部分后跑它。
- **`make check`**（T4，2026-11-30）：`tools/check.sh`：构建、单元测试、层的检查、生成的表、fuzz 种子回放、Windows 和 Linux 的交叉语法检查（`check-cross.sh` 8 个文件同时）。先构建，其余互不相干，一起跑（2026-12-25；之前一项接一项，约三分钟），总时间就是最长的那一项：约 65 秒（单元测试），新工作树第一次 143 秒（要编译 45 个 fuzz 目标，多占 1.2 GB）。没过的一次全报出来，不停在第一个。`make hooks` 把 `tools/hooks/pre-push` 装进 `.git/hooks`，推送前先跑它（`YCODE_NO_CHECK=1 git push` 跳过）。自测不在里面，全量照旧用 `tests/run.sh`。
- **新工作树**（2026-12-25）：`tools/worktree-setup.sh` 写在 `.ycode/run.json` 的 `worktree.setup` 里，YCode 开的工作树经你同意后自己跑（手动就在工作树里跑一次）：子模块从本机主目录的那一份拿（`.git/modules`，不联网，指针指向还没推送的提交也行），链上不进版本管理的 zig（`check-cross.sh` 要用），再编译一遍，共约 42 秒。

## 大仓库和大文档的基准（T6、K11，2026-11-30）

`tests/bench.sh` 新加的十项只记录（`rec`），不报 OVER；默认的一组没有它们，要点名：`tests/bench.sh tree mention mention-group quickopen difftab gitlist threads mdpreview type-src checkpoint wtcreate`。`mention`、`quickopen`、`checkpoint`、`wtcreate` 用一个 5 万个文件的仓库（第一次跑时生成，约 20 秒）。冷启动拆成两条（K11）：`start-own`（总时间减去 AppKit 建窗口、减去第一次取事件 `start-wait`）预算 40 ms，超了算回归；总时间只记录。2026-12-23 在空闲的机器上复测：总共 376–410 ms，建窗口 250–300，第一次取事件 54–109，ycode 自己 8–9 ms。`start-wait` 原来算在我们头上，所以一直 OVER；`sample` 看到它全在 `nextEventMatchingMask` 里和窗口服务器来回，一个 20 行、只建一个窗口的 AppKit 程序同样要 69–97 ms（建窗口 266–338），不是 ycode 能省的。`open`（1 GB 文件）先把文件读一遍再开，把磁盘的时间单独打印：内存紧的机器上刚写完的文件已经不在缓存里，量到的 1.5 s 是磁盘；在缓存里是 215–290 ms。

| 基准 | 改之前 | 改之后 | 改了什么 |
|---|---|---|---|
| `tree`：3300 行全展开，每帧 p95 | 4.31 ms | 1.04 ms | U1（只建视口里的行，扁平表按代数重建）、U2 |
| `mention`：5 万个文件，`@` 列表每帧换查询 | 2.52 ms，键 512（满） | 2.03 ms，键 15 | U2：没展开的目录不订阅 |
| `mention-group`：32 个成员、共 6.4 万个文件，`@` 列表每帧换查询（12-24） | 5.35 ms（不分片） | 1.86 ms | 每帧最多打分 1.5 ms，剩下的下一帧接着打 |
| `quickopen`：同上，⌘P | 2.21 ms，键 512 | 1.24 ms，键 15 | U2；U9（超过 2 万个文件时每帧打分 1 ms，先显示已有的最好结果） |
| `difftab`：两侧各 480 KB 的 C 文件 | 每帧 0.30 ms；解码 36.4 ms | 每帧 0.42 ms；解码 0.13 ms | U5 已在测之前做了；U11：大于 32 KB 的 diff 在 UI 自己的线程上着色，之前显示无色（`difftab-decode` 是资源解码在 UI 线程上最长的一次，`difftab-spans` 确认颜色到了） |
| `gitlist`：300 个未跟踪文件 | 1.10 ms | | 不改（达标） |
| `threads`：500 个会话，搜索全命中 | 0.94 ms | | 不改 |
| `mdpreview`：300 KB、1500 个标题，滚动 | 6.48 ms | 1.17 ms | U10（视口外的节用占位块，分屏时不用：滚动同步要每个块做锚点）、节数上限 256 → 2048 |
| `type-src`：1.5 MB 源文件按键 | 2.67 ms | | 不改 |
| `typefind`：9 MB 的 `sqlite3.c`、查找条开着时按键（12-02，预算 4 ms，超了报 OVER；不在默认的一组里） | 8.88 ms | 1.42 ms | 大文本的查找进分析线程（U12） |
| `checkpoint`：5 万个文件，发消息到 agent 开始 | 445 ms | | K2 已在测之前做了 |
| `wtcreate`：5 万个文件，建工作树 | 2.7 s | | 暂不做快速检出 |

`mention` 每次按键约 2 ms（5 万个文件），12-24 起分片，再多也不超过它。

同一批的小改动：K3（线程索引快照里每个条目的行数和输出长度按条目版本缓存，流式追加时增量数行，快照只重数变过的条目）；S3（UI 的 `model_thread` 改成开放寻址表，删掉的留墓碑，墓碑多时原大小重建）；S4（草稿缓冲按需分配：`ui_draft(t)` 第一次用时分配 16 KB，只读用 `ui_draft_text`、`ui_draft_has`，不分配）；U14 只改了常驻的状态栏额度（按资源版本、agent、语言缓存文字）。量过或核过后不做的：U7、U8（数字达标）、U13（已经每秒最多一次）、U15（没有基准支持）。

## 争用（V3，2026-12-04）

`tests/bench.sh contention`，本机 Release，两次（第二次带 `YCODE_TRACE_RES=1`），毫秒，p50 / p95：

| 要的东西 | 安静 | agent 在跑 |
|---|---|---|
| git 状态 | 100–123 / 115–127 | 96–98 / 261–263 |
| 工作区改动（`RK_CHANGES` 第 0 轮） | 153–166 / 153–206 | **747–796 / 875–1104** |
| 根文件夹（501 个条目） | **190–216 / 208–244** | 48–51 / 233–317 |
| 一个子文件夹（100 个文件） | 50 / 58–61 | 46–50 / 68–82 |
| 文件索引 | 76–93 / 77–99 | 69–166 / 136–320 |
| 分支 | 36–54 | 36–43 / 108–313 |
| 对话的一页 | 1–2 / 1–3 | 2–3 / 8–10 |

core 的车道（`RK_STATS`）：GIT 车道排队 p95 512 ms，第一次最长 13.3 s、有一个任务跑了 27 s（第二次最长排队 3.3 s、最长运行 3.5 s；27 s 那次没有复现，没查清）；IO、DB 车道排队都在 1 ms 内。追踪看到的：

- **checkpoint 和 turn 统计**（KEEP、按仓库串行）在 5 万文件的仓库上每个 1.5–1.9 s，彼此排队 2–3.3 s。turn 前的 checkpoint 挡着消息，所以这里每发一条消息要等 4–5 s 才开始；同时它们占着 GIT 的位置，git 状态、改动、文件索引的读取在后面等 100–850 ms。V4（拆出 `GITW`）对准的就是这个。
- **`RK_CHANGES` 每次重算 660 ms**（对每个改动的文件算准确的 +/-），agent 在写时每秒算一次，又占着 GIT 的一个位置。它比 git 状态本身贵得多，V8 的“只对变了的文件算”要先做这一部分。
- **根文件夹安静时也要 200 ms**：一次 `check-ignore` 带 501 个名字；V5。
- **对话页不受影响**（DB 车道空着）：长会话的骨架是 V1 的缺陷，不是排队。

**第 2 步之后**（12-04，V4、V5 的节流，两次）：GIT 车道最长排队 0.67 s（之前 3.3–13 s）；有负载时 git 状态 p50 / p95 96 / 120 ms，文件索引 72 / 111，分支 36 / 93，子文件夹 50 / 82，页 2 / 9；没变的：工作区改动 714 / 778（自己的计算），根文件夹 224 / 270（重新取时的 `check-ignore`）。排队挪到了 GITW：turn 统计每个 1.85–3.2 s（checkpoint 1.6–3 s、diff 0.13–0.7 s），下一条消息的 checkpoint 在它后面等 1.8–3.2 s（V13）。

**第 5 步之后**（12-04，V8 的一部分：一个文件夹的改动和一轮的 diff 用两次 `git cat-file` 读全部文本，原来每个文件一到两次 `git show`；文件夹的忽略标记用一次 `ls-files --ignored --directory`，原来 `check-ignore` 分批；同时 checkpoint 不再每轮重建 index）：有负载时 p50 / p95：工作区改动 811 / 1522 → **103 / 121 ms**，根文件夹 216 / 256 → **66 / 88 ms**，git 状态 93 / 114，文件索引 92 / 121，分支 35 / 49，页 1 / 21；安静时根文件夹 184 → 66 ms。GIT 车道排队 p95 1024 → 128 ms、最长 1550 → 262 ms；UI 侧“什么都没显示时等多久” p95 1024 → 128 ms。GITW 最长一次 627 ms，同样时间里 agent 跑 16–18 轮（第 1 步时 5–8 轮）。

## 卡顿：会话多、agent 在跑、Debug 构建（2026-12-04）

用户反馈“会话、项目一多，文件树展开、打开文件、diff、git 都变卡”。查的结果：

- `tests/bench.sh busy`（只记录）：选中的项目里新开 0、2、4 个会话，mock 的 “stream” 每 30 ms 一块地流式输出，同时文件树的 `src` 每 12 帧展开或收起一次，记 300 帧。Release：每帧构建 p95 0.12 / 0.27 / 0.29 ms，帧间隔一直是 17.8–17.9 ms（60 Hz），一帧最多应用 18 个事件。流式的会话多了并不让帧变慢。
- `tests/bench.sh codeblock tools`（2026-12-23，SC22；预算 1 ms，不在默认的一组里）：8 条回答，每条一个 3,000 行的代码块，滚动；200 个工具调用，详情全部展开，滚动。Release，p95：
  - `codeblock`：7.3 → 1.4 ms（同一台机器、同样的时候交替跑各 3 次）。CPU 全速时是 0.45 ms，空闲降频时 1.4 ms，同一个程序两次之间会差三倍，所以要新旧两个程序交替跑才能比；预算按全速算。原来画每一行、每帧逐字节算哈希、量 512 行的宽度；现在只画窗口里的行，哈希一次 32 字节，宽度按代码的哈希留着（64 块），CUI 的 Markdown 用 `memchr` 切行。
  - `tools`：0.2–0.36 ms，没超，详情的解析缓存（24 份）不用改：300 帧里只解析 206 次。
- `tests/bench.sh unfocused`（2026-12-23，SC18；看不见时每秒帧数的预算 2，看得见但没有焦点时 20，其余只记录）：4 个 agent 流式、窗口不动 8 秒，记每秒帧数和界面进程的 CPU（自测里 core 在同一个进程，也算在内）。Release，前 → 后：

  | 情形 | 帧/秒 | CPU（一个核） |
  |---|---|---|
  | 失焦，4 个会话在别处跑 | 29.7 → **0.2** | 2.5 % → 0.3 % |
  | 失焦，正看着其中一个流式的会话 | 63.7 → 16.0 | 6.2 % → 1.7 % |
  | 失焦，什么都没跑 | 2.1 → 0.2 | 0.2 % → 0.0 % |
  | 有焦点，4 个会话在别处跑 | 29.8 → 29.8 | 2.0–2.5 %，不变 |

  2026-12-25 起循环动画按“看不看得见”停，不按焦点（`docs/ui.md` 的“循环动画在看不见时停住”），上表“失焦”的数字现在是“看不见”的（`YCODE_BENCH_UNSEEN=1`）。同一轮量的（机器上有别的负载，CPU 只在这一轮里互相比）：

  | 情形 | 帧/秒 | CPU（一个核） | 预算 |
  |---|---|---|---|
  | 看不见（盖住、最小化），4 个会话在别处跑 | 0.2 | 0.5 % | 2 帧/秒 |
  | 看得见但没有焦点，4 个会话在别处跑 | 14.6 | 3.0 % | 20 帧/秒 |
  | 看得见但没有焦点，正看着其中一个流式的会话 | 35.5 | 7.7 % | 只记录 |
  | 有焦点，4 个会话在别处跑 | 29.7 | 4.2 % | 只记录 |
  | 看得见但没有焦点，什么都没跑 | 0.2 | 0.1 % | 只记录 |

  12-23 那次看着流式的会话时剩下的帧：每 0.2 秒一次的唤醒（`ui/waker.c`），加上新出现的代码块自己的入场过渡。`tests/run.sh` 用调试构建跑两种：看不见时超过 2 帧/秒失败；看得见但没有焦点时不在 8 到 20 之间失败（太少就是动画又停住了）。真实窗口的遮挡通知自测测不到（窗口是隐藏的），12-25 用一个小程序核对过：盖住、收起、再露出来，动画停住和接着走都对。
- **Debug + ASan 构建慢约 5 倍**：`tree`（3300 行）p95 1.26 → 6.21 ms，`threads`（500 个会话）0.96 → 4.52 ms，这还只是构建，不含绘制；运行中的用户进程（`./build/ycode`，ASan）的采样里绘制（`cui__paint_node`）比构建还多，运行中的行有扫光动画（`kit_paint_sweep`），agent 在跑时窗口一直 60 fps 重绘。所以 ASan 构建下窗口内容一多，一帧就接近 16.7 ms，看起来就“卡”。日常使用用 Release（`tools/package-macos.sh` 出的 `build-release/dist/YCode.app`），ASan 构建留给测试。
- `YCODE_BENCH_BIN=<路径>` 让 `bench.sh` 量一个现成的构建（不构建、不改它的配置），比如 `YCODE_BENCH_BIN=$PWD/build/ycode tests/bench.sh busy tree`。
- 用户的数据（8 个项目、40 个会话、4500 条）在 Release 的基准规模之内；Release 下还卡的话，在操作时对 UI 进程 `sample <pid> 10` 看热点。

## 内存基准的 19 MB（K10，2026-11-30）

`memory` 基准在同一个提交上来回跳两种值：约 124 MB 和约 143 MB，第一个提交（35aa14f）和现在（c8cf772）都一样，所以不是哪次改动加的。`YCODE_BENCH_HOLD=<秒>` 让基准量完后停住，用 `footprint -p <pid>` 看分类（脚本在 `tmp/k10/foot.sh`，不进版本管理）：差别全在 **IOSurface**（36 MB 对 55 MB），malloc（17–19 MB）、显卡自己的 50 MB、映射的文件都一样。多出来的正好是两块窗口大小的面（900×700 点、2 倍缩放：1800×1400×4 字节 ≈ 9.6 MB 一块），是系统的 drawable 池有时多留的缓冲，属于固定开销，不压。预算 150 MB 按高的那种算；以后要看随数据增长的部分，看 `footprint` 里的 MALLOC 各项，不看总数。

## 常驻进程的内存（2026-12-04，第 11 批）

托盘和 core 常驻要付多少。Release（`build-bench/`），`proc_pid_rusage` 每 0.1 s 采样；RSS 含共享框架页，footprint 是系统计入的私有内存：

| 进程 | RSS | footprint |
|---|---|---|
| core 单独（空数据目录） | 12.8 MB | 4.5 MB |
| core（与真实托盘并存） | 12.6 MB | 4.2 MB |
| core（socket 模式，4 个 agent 流式 + 真实数据） | 14.7 MB | 5.8 MB |
| 托盘（`YCODE_TRAY_TEST`，无图标） | 10.1 MB | 2.5 MB |
| 托盘（真实菜单栏图标） | 45.8 MB | 12.4 MB |
| 窗口（`busy`，4 个 agent 流式，隐藏窗口） | 中位 97.2、峰值 134.9 MB | 中位 118.8、峰值 196.0 MB |

- core 常驻 4–6 MB footprint，可以默认常驻；600 s 的空闲退出只留给无托盘、无头的场景。
- 托盘带上 AppKit 菜单栏项后 footprint 12.4 MB（RSS 45.8 MB，几乎全是共享框架页），比 core 大；`tray-resident.md` 里“托盘是几 MB 的小进程”只在无图标的 2.5 MB 上成立。
- 分开两个进程合计 16.6 MB footprint、58.4 MB RSS。第 11 批把托盘并进 core 进程，省一份基础库、一个进程和一条 IPC。
- **合并后**（2026-12-04，Release `build-rel/`，空数据目录，启动 4–5 s 后 `vmmap --summary` / `footprint`）：`ycode --core` 带真实菜单栏图标 **13.7 MB footprint、49.9 MB RSS**（比分开时少 2.9 MB、8.5 MB）；无托盘（`YCODE_NO_TRAY=1`）4.4 MB / 12.9 MB；托盘测试模式（`YCODE_TRAY_TEST`，无图标）4.8 MB / 14.5 MB。
- 窗口从 37 MB（`bench.sh memory`，空闲、开着 10 万行文件）到 119 MB 中位、196 MB 峰值（4 个 agent 流式）：窗口进程不能当常驻进程。
- 序列化（进程内 + `YCODE_WIRE=1`，只算编解码，不含套接字读写和内核拷贝）：4 agent 流式帧 p95 0.13 → 0.24 ms；1 万条会话打开 38 → 40 ms、滚动 p95 0.43 → 0.81 ms；4 万行终端帧 p95 0.09 → 0.17 ms。走内存只省 0.1–0.4 ms/帧，所以不做“窗口与 core 同进程”。
- 测量脚本不在版本管理里（`/tmp/yc-proc-measure2.sh`）；macOS 沙箱禁止 `bind` 套接字，要在普通终端跑。

## 用量统计的索引（第 13 批第 1 步，2026-12-08）

本机日志 12.6 GB（Claude 2.8 GB / 421 个文件、Codex 1.1 GB / 2585 个其中 2509 个 `.zst`、omp 8.1 GB / 2290 个），Release `build-rel/`，空数据目录加上 models.dev 的缓存，`YCODE_USAGE_DELAY_MS=200 build-rel/ycode --core`：

| 项 | 数字 |
|---|---|
| 第一次全量索引 | 20–22 s 墙钟、17 s CPU；`usage.db` 26 MB（9189 行小时和、63 万条去重键） |
| 之后每一轮（stat 5297 个文件 + 读新写的字节；这段对话在写 Claude 日志） | 74–87 ms（预算 200 ms）；第一轮 324 ms |
| core 的 footprint | 启动后 18 MB，索引完 22 MB，峰值 38 MB（预算：常驻多 8 MB 以内） |
| ASan 构建的第一次全量 | 约 1 分钟、50 s CPU |

- **和 ccusage 20.1.2 对账**（`ccusage claude|codex daily --json --offline`，按本地日）：Claude 33 个过去的日子四种 token 逐日完全一致，只有今天不同（这段对话还在写）；费用 $7174 对 $7174。Codex 96 天逐日完全一致；费用 $13786 对 $14423（价格来源不同：我们用 models.dev，它用 LiteLLM 和速度档的倍率；都是估算）。omp 没法对：ccusage 的 `pi` 只读 `~/.pi`。
- 对账时找出的：Codex 旧格式的 fork（`forked_from_id`，只有一个 `session_meta`）会把父会话的 `token_count` 连同累计数复制进来，时间戳全是 fork 那一刻；第一版按“出现别的线程的 session_meta”判断，漏了它们，6-12 和 6-23 两天多算了 0.67%。改成看 `turn_id`（UUID v7，时间早于本会话 id 的是复制来的）后一致。
- **内存**：最早索引完 footprint 77 MB，其中 46 MB 是 macOS 26 的 xzone malloc 缓存起来的已释放大块（`vmmap --summary` 的 `MALLOC_LARGE (empty)`；用 `MallocLargeCache=0` 启动降到 17 MB，证实全是缓存）。自己建 malloc zone 没用：xzone 的段缓存是全进程共用的，`malloc_destroy_zone` 不还。最后的做法是 `os/memzone.h`：一批的读缓冲、行缓冲、yyjson 的解析、zstd 的窗口都从 zone 拿，128 KB 以上的块直接 `mmap`，释放即 `munmap`。models.dev 的 8 MB 读入和解析（峰值约 25 MB）也改用它：之前每次启动 core 都多留 23 MB（41 → 18 MB）。查法：`MallocStackLogging=1` 启动，`vmmap` 找 `MALLOC_LARGE (empty)` 区，`malloc_history <pid> <地址>` 看是谁分配的。
- **额度（第 3、4 步）**：QUOTA 用 `tests/mock_api.py` 的各家额度路径（key 决定回答），QUOTACLI 用 mock 的 CLI（`MOCK_CLI_QUOTA=1` 时回答）。自测一律不问本机真实的 CLI（`YCODE_SELFTEST` 设着时只问 `agents.json` 标了 `quota.cli` 的）；要用真实的手动跑：`YCODE_QUOTA_REAL=1 YCODE_SELFTEST=<proj> YCODE_DATA_DIR=<空目录> YCODE_SELFTEST_QUOTACLI=1 build/ycode`（不花额度：Claude 的 `get_usage`、agy 的 `/usage`、omp 的 `usage` 都不开对话；断言里等的“花了的 agy”在真实环境里没有，看截图就行）。
- **额度（第 5 步）**：QUOTA 加了火山（`YCODE_TEST_VOLC_URL` 把控制面 `open.volcengineapi.com` 换成 mock，mock 只认 `TESTAK` 的签名头）和 new-api 的钱包（`/api/user/self`，access token `user-token`、用户 id 7）；PROVIDERS 最后在对话框里按“测试”（`ui_provider_test_quota` / `ui_provider_test_quota_run`）。`fuzz_usage` 的第一个字节另有 0x80（OpenCode 的一行 JSON）和 0x40（agy 的 protobuf），种子在 `tests/fuzz/corpus/usage/{opencode,agy}`；60 秒：`fuzz_usage` 221 万次、`fuzz_quota` 331 万次，无崩溃。
- **界面小修的全量**（2026-12-09，折叠记住、代码块横向滚动、输入法预编辑、后台任务完整命令、“/”后的光标）：第一次 341 过、6 败，其中 SETTINGS、MARKS（两处）是脚本替换误改了自测的同一行，SCROLLFOLLOW 是代码块变成滚动区后、自测帧中间注入的滚轮落到了短代码块上（CUI 选目标的修复，见 cui.md），都改了；第二次 341 过、6 败：KEPT、WTROW ×2 已知，bot auto mode 负载下偶发（已知），tray 的无响应窗口、start_thread 的模型和思考强度这两项第一次全量是过的，第二次失败，单独重跑被中断、没有结论（之后撤掉了 ⌘/Ctrl + 滚轮，改动只在 CUI 的滚轮修饰键和设置页，跑了 SETTINGS、KEYS、WIDECODE 和 CUI 测试，没有再跑全量）。
- **第 13 批第 5 步的全量**（2026-12-09，批结束）：341 过、2 败，两个都是组 24 的 WTROW（当天查清、已修：工作树路径的两种写法，见 search-git-terminal.md 的“Git 视图的工作树行”）。
- **第 13 批第 4 步的全量**（2026-12-09）：335 过、8 败。这一批的 4 个（usage statistics ×2：前面的场景的 core 在测试数据目录里索引了本机真实的日志，现在自测没设 `YCODE_IMPORT_HOME` 时不索引、USAGESTATS 前先删 `usage.db`；quotas：断言的正则；quotas CLI：`run.sh` 里 mock 的 Claude / Codex 没标 `quota.cli`）改了，`ONLY=7,8,15,24,26` 重跑都过。其余 4 个：long request card、bot auto mode 重跑过了（负载下偶发）；WTROW、KEPT 是下面记着的已知失败。
- 计数在 `RK_STATS` 的 `usage` 一行；`YCODE_USAGE_TRACE=1` 每轮在 stderr 打一行耗时；`YCODE_USAGE_RESCAN_MS` 改扫描间隔（默认 10 分钟）。

## 布局重构的截图比对（第 14 批 L0，2026-12-09）

- `tools/shot-diff.sh capture <目录> [ycode]`：用自测 `LAYOUTSHOTS` 在 `1400x900`、`1100x600`、`900x700` 三种窗口下各截 11 张（A：文件、搜索、Git、无侧栏、会话标签；C：页、面板里的文件、抽屉、最大化、无侧栏、启动页），动画关闭、每个状态停 1.5 s 后截，不开终端（shell 的提示符是用户自己的）。一次约 2 分钟。
- `tools/shot-diff.sh compare <a> <b>`：逐字节比；不同的在 `<b>/diff/` 出差分图（Python 有 PIL 时）。
- 基线在 `tmp/layout-base/`（不进版本管理）。同一构建连拍两次 33 张逐字节一致（12-09），所以 L 线每一步“截图一致”就是这个比较的结果。换了构建类型、字体或 CUI 后要重拍基线。
- 第 14 批其余的自测（都在第 21 组）：`PROJSUM`（项目汇总、看过、挪项目、底部 Dock 的把手恰好扩散一次；要第二个项目文件夹，值是它的路径）、`TILES`（图块每种状态的截图，深浅两套；换状态时在播；关掉动画后不要帧：`kit_tile_test`）、`LAYOUTBENCH`（工作台，1400x900、900x700）、`DOCK`（值是放 60 个项目文件夹的目录：rail、悬停卡片、真的拖动排序、底部 Dock、自动模式、项目图片；1100x600、900x700）。注意：隐藏的测试窗口一秒只画十来帧，`kit_fold_progress` 这类按帧走的动画要更久才到头，等它的检查用 `STILL_WAITING`，不要按固定时间。
- 第 14 批收尾的全量（2026-12-09）：348 过、2 败，都是第 24 组的 WTROW（已知）。
- **测试不依赖 `research/`**（2026-12-10）：它不进版本管理，新建的 worktree 和别的机器上没有它。造长历史的脚本原来在 `research/bench/history/inflate.py`，第 8 组的长对话和同组后面的“第一帧”因此在 worktree 里必然失败；现在是 `tests/inflate_history.py`（`tests/run.sh`、`tests/bench.sh` 用它，`tests/windows/push.sh` 不再单独拷 `research/`）。测试和工具只能用仓库里的文件。
- **第 32 批（同步上游 CUI、YKit 的新部件）的全量**（2026-12-28，worktree `ycode/kit-widgets-cui-sync-554`，`JOBS=5`）：B3 之后 634 过、4 败，其中长请求卡片和主会话面板是真的（自动换行的文字最窄变成了最长的词，把容器撑宽，改在 `kit_text`），另两项是负载。B4 做完再跑一次：639 过、1 败，“socket: a second core ran”（第 9 组；第一个 core 5 秒里没起来），单独重跑通过。C 步只跑了改到的几组。
- **第 32 批前后的性能**（同一天，Release，两边交替各 3 次）：打字 p95 前 4.32 / 3.96 / 4.41 ms，后 4.02 / 4.13 / 4.40 ms（预算 4：同步之前就在线上）；内存 137 MB、app 13.4 MB（预算 14），前后一样；其余各项都在预算里（滚动 0.82、对话 2.66、打开对话 37、最大化 18.9 ms）。
- **手机的远程桌面和文件，和“远程环境的文件和端口”合到一起后的全量**（2026-12-31，worktree `ycode/ycode-iphone-670`，`JOBS=5`）：689 过、1 败，墙钟约 23 分钟。败的是第 29 组的“the helper killed is started again”：它用 `pgrep -n` 取最新的 `--remote-host`，而同一组里 `rtools-ui-check.sh` 同时也在起辅助进程，杀的是别人的。改成只取自己那个 core 的子进程，`ONLY=29` 重跑 78 项全过。**测试里要按进程名找进程时，限定到自己起的那个的子进程**。
- **第 28 批第 1–3 步（多账号：隔离表、检查、agy）的全量**（2026-12-25，worktree `ycode/accounts-28-461`）：597 过、0 败、2 跳过（desk、desk-host：worktree 旁边没有 `yremote-lab`）。
- **第 18 批第 1 步（ybase）的全量**（2026-12-20，worktree `ycode/libs`）：4 败（remote 的直连两项、each project keeps its tabs、markdown 的 README HTML），都在负载最重的第 29、21、5 组；`ONLY=5,21,29` 重跑全过。ycode_unit 5970 项 + ybase 自己的 1131 项 = 搬家前的 7101 项。
- **文件系统层的全量**（2026-12-13，worktree `ycode/fs-layer`，`docs/design/os/fs.md`）：macOS 375 过、1 败；102windev 354 过、3 败（跳过照旧）。两边共同的一败是 `run.sh` 的 `rename()` 检查碰上 `os/fs.h` 注释里的字样，改了注释。Windows 另两项：talking to a driven thread（`back=0`，之前的 Windows 全量就是这样，未变）；socket 的 core killed and back（场景的那一行没出来却报 passed，即上面记的偶发）。`ONLY=10` 在 102windev 单独重跑两次：core killed and back 都过，automations' runs cut off by a killed core 都败（等两个运行都在等审批时超时）；同一台机器上 `master` 单独跑第 10 组也是这项两次都败（另有三项 socket 失败），所以不是这一批带来的，是第 10 组单独跑时的已知问题，没查。
- **远程第 9 批收尾的全量**（2026-12-14，认领码、浏览器登录、中转节点的测量和选择、状态栏的环境选择、分享码的二维码）：第一次跑到一半中断（跑的时候改了 `run.sh`：bash 边跑边读脚本），重跑 401 过、4 败：长请求卡片（负载下偶发，已记）和第 10 组 socket 的三项（a turn left running、the core went with the window、the turn done meanwhile）；`ONLY=10,26` 重跑 43 项全过。另有 `tools/orb-e2e.sh` 全新跑一次全过（见“真机测试”）。
- 发送前翻译的全量（2026-12-10，在 worktree 里）：354 过、8 败。长对话、第一帧是上一条说的缺 `research/`，补上后第 8、21 组全过；插话（Codex）、搁置区满、长请求卡片、杀掉 core 后的自动化、Dock 侧栏 900×700 是负载下偶发，`JOBS=3` / `JOBS=2` 重跑都过。
- 回复翻译的全量（2026-12-09）：350 过、2 败（第 10 组 socket 的 RESTARTCHAIN `expired=0`、第 24 组 bot home），`ONLY=10,24` 重跑 93 项全过，负载下偶发。
- Dock 和项目切换这批的全量（2026-12-10，`adbcd2b`：移除项目保留会话、切项目聚焦待验收 / 运行中、图块命名和运行动画、点通知切项目、Markdown 打开方式）：355 过、8 败（DOCK 的底部悬停卡片 ×2 `card=0`、AGENTMARK 没跑到场景却报 passed、PARKFULL、ENVTIMEOUT、STEER 的 codex、TERMATTACH `replayed=0`、socket 的 core 被杀后续跑）；`ONLY=4,5,8,9,11,13,15` 重跑 85 项全过，负载下偶发。
- 数字（2026-12-09）：Dock 打开、61 个图块，构建一帧最长：Release 0.106 ms（无图）、0.224 ms（有图）；Debug+ASan 0.37–0.9 ms。预算 0.3 ms 按 Release 算。

## 在 Windows 上跑（102windev，2026-12-01，第 7 批线 C）

- 构建见 `docs/platform.md` 的“Windows 实机”。跑测试用 Git for Windows 的 bash：`tests/windows/run-on-windows.sh`（拷到那台机器的 `~` 下）设 `TMPDIR` 为 Windows 写法的路径、`YCODE_TEST_PYTHON` 为 Miniconda 的 `python.exe`（`python3` 在那里是应用商店的占位程序），再调 `tests/run.sh build/Debug/ycode.exe`；单个场景用 `tests/windows/selftest-on-windows.sh`（照 `tmp/st.sh`）。经 ssh 起的窗口是隐藏的，截图正常（`YCODE_SHOT_DIR`），所以**不需要桌面会话或计划任务**。
- `tests/run.sh` 为此加了 `YCODE_TEST_PYTHON`，交给原生程序读的路径用 `cygpath -m` 转成 `C:/...`。
- **第一次全量**（MSVC Debug，不带 ASan）：203 项通过，56 项失败，最慢的组 24（1142 s）。失败的：
  - socket 模式（窗口和 core 分两个进程）全部 14 项：a core ended under the window: its tabs not doubled、review notes、no core processes started、the other window's commit、two windows、a second core ran (1)、no late fallback、a turn left running、the core went with the window、the turn done meanwhile、quit completely、the core killed and back、a core that loses the lock, started again、not started again ()。
  - 其余 42 项：terminal flood (queue_peak_kb= slowest_frame_ms=)、browse a project without a thread、files changed by someone else、terminal Kitty image、many scripts in chat and terminal、system fonts per character、context menu、sidebar width dragged、a cut row shown whole、file content as a resource、search and file index as resources、search: include, exclude, drop a hit、git: commit the ticked files, discard (committed: README.md src/main.c  main_back=1)、tree: new file with folders in its name、quick open motion、branch card (HEAD made-here)、sidebar: hide and show buttons、terminal panel: tabs, height、terminal: select, copy, scroll while selecting、markdown preview: the outline、editor: menu, bookmarks, formatting、editor: a full park area loses unsaved edits、start: a hung login shell (agents after 0 ms)、terminals in the thread page's panel (C)、thread page layout (C)、commit message by an agent; a failed commit kept for it、agents' own sessions listed and imported、a pasted picture: kept, attached, sent、a request answered from the thread list、a long thread、first frames, or the Git dot、profiles: accounts and providers of one CLI, a thread switched between them、providers: a key, the models listed and ticked, Claude Code and Codex on it、git fails twice, then works、git: failure and retry、a worktree's folder gone, made again、lint: an installed checker's error、tray、background tasks: output shown, stopped、network pictures、editor: rename in block, word completion、storage。
  - 其中 tray（菜单栏程序只有 macOS 的）是预期的；其余要按线 C 第 2、3 步逐类查（终端/ConPTY、文件监视、字体、git 子进程、单独的 core 进程）。
- **之后**（2026-12-01 至 12-02，逐类查完；平台上的规矩记在 `docs/platform.md` 的“Windows 实机：跑起来以后踩到的”）：第二次 228 通过 38 失败，第三次 246 / 19，第四次 246 / 18，第五次 253 / 6（跳过 5），第六次 255 / 4（跳过 5；剩下的 4 项：Markdown 大纲、编辑器菜单的格式化、停放区满、对话框，单独跑那两组都通过，只在 6 组并行时失败——后来查清是组号对错了，那三项各有原因，已修）；12-02 GUI 子系统、托盘、`.cmd` 都在时 256 / 2（跳过 6）；当天最后一次（菜单栏、角色头像、派活的列表、MCP 测试连接、技能监视和更新都在）258 / 1（跳过 6：“旧的忙着的 core 退出”只等了 2 s，改成最多等 10 s）：剩下两项（未保存的改动跨标签保留、Markdown 分栏一起滚）单独跑那两组都过，全量里偶发，场景本身没跑到（输出里没有它的那一行，却报 passed），没查清。按原因：
  - socket 模式的 14 项：core 换不了 `run` 文件（`rename()` 不覆盖），detached 的 core 环境是空的（没有 Path，每条命令都慢），继承了窗口的标准输出（托盘那项挂了一小时），ConPTY 改变大小时整屏重画（TERMATTACH 从最后一个 `ESC[H` 数）。
  - 一项坏了整组：`YCODE_PROMPT` 里的韩文在 936 代码页下不是 UTF-8，之后的 agent 全起不来（EINVAL），同组后面各项都数到那条错误。加了 UTF-8 的 manifest。
  - 测试自己的：Python 的 mock 按控制台代码页读写（改成 UTF-8）；给终端的命令按 PowerShell 写，等提示符出来再输，回车 0.3 s 后单独发；`.sh` 的替身（假 git、假 curl、写提交信息的）经 `sh` 起；`ln -s` 在 MSYS 里是复制，改成 junction；Git for Windows 的 `core.autocrlf`；同一秒写的两个文件谁新是随机的；0600 只在 POSIX 上查。
  - 产品的：Windows 路径（`C:\…`）不算绝对路径（后台任务的输出），删 worktree 时它的空闲 agent 占着文件夹，被杀的 git 不重试（退出码 > 255），商店的 `python3` 占位。
  - 跳过的（`skip`）：登录 shell（Windows 不捕获）、Kitty 图片（过不了 ConPTY）、C 页的两项（102windev 的屏幕 1024×768，比窗口窄：`YCODE_TEST_NARROW_SCREEN`）、手删 worktree 文件夹（ACP 的 agent 不休眠，它在里面跑时删不掉）。
  - 负载下的：6 组并行时，一个文件打开、格式化器、PowerShell 起来都可能超过原来的等待（16 核，进程启动慢，可能是杀毒的实时扫描）；等待改成等到为止（有上限），线程没加载好时不跳过文件那几步。
- **`ONLY=` 用的是 `run.sh` 里 `#@ group` 的编号，不是 `tmp/logs/fail-g<NNN>-…` 里的组文件序号**（两者不同，12-02 因此把三项错当成负载问题）。
- **失败的输出**：每个失败的检查把整段输出写进 `tmp/logs/fail-<组>-<行>.txt`（组文件里的行号），在 Windows 上取回来看：`scp '102windev:ycode/tmp/logs/fail-*' …`。单组：`ONLY=8 bash ~/ycode/tests/windows/run-on-windows.sh`。


### 第二轮（2026-12-10 至 12-11，102windev）

问题清单和修复方案在 `tmp/win-test/`（本地，不进版本管理）。

- **上次推送后 MSVC 编不过**：`core/usage/qparse.c` 无条件 include 了 `<strings.h>`，`tests/unit/test_usage.c` 用了 `setenv`。两处都改了。`tools/check-cross.sh` 现在也编 `tests/unit`（只报错误），`tools/check-deps.sh` 查不在 POSIX 分支里的 `<strings.h>` 和 `setenv` / `unsetenv`。顺带，下面记的 check-cross 那两处老错误现在也没有了。
- **修前**：第一次全量 329 通过 / 25 失败 / 11 跳过，单元测试 3 项失败（`TZ=Asia/Shanghai` 在 MSVC 的 CRT 里是 UTC）。逐项查过后，产品问题有：bot 自动模式在报告等 git 信息的空档里把链结束了（轮次上限失效，`auto.c`）；带 url 的 Claude 档案模型显示成 `opus`（`yc_claude_options` 的别名反查）；重装 skill 误报“链接指向别处”（junction 读回来是反斜杠）；侧栏浮起和 Dock 的“自动”用了两种算法；标签的 canvas id 按下标生成（关掉前面的标签后第一帧取到旧矩形）。其余都是测试按 POSIX 写或时序没等够，平台上的规矩补进了 `docs/platform.md` 的“第二轮实机测试查出来的”。
- **修后**：单元测试 Windows 5140 项、macOS 5268 项，都是 0 失败。macOS 全量 367 通过 / 0 失败。**Windows 全量 350 通过 / 0 失败 / 13 跳过**（12-11，最慢的组 24，965 s）。跳过的 13 项：Kitty 图片；滚轮的回显；Markdown 大纲、C 页两项、bot 页（屏幕比窗口小）；菜单栏；登录 shell 两项；手删 worktree 文件夹；worktree 的 Git 行和带分支删除（测试用 sh 提交）；应用内更新（只在 macOS）。
- **102windev 的屏幕把窗口夹到 1028×780**，所以那里的自测都是在这个大小下跑的。要大窗口的检查打 `selftest: window clamped`，不判（长审批卡片的大尺寸几档、bot 页记 skip）。
- **真实 agent（OpenCode Go 订阅）**：档案 `ocgo-codex`（codex-cli，`https://opencode.ai/inference/go/openai/v1`）和 `ocgo-claude`（claude-code，`https://opencode.ai/inference/go/anthropic`），模型用 glm-5.3-flash。OpenCode Go 认 Claude Code 和 Codex 自带的会话头；直接 curl 会报 `MissingSessionID`。102windev 上装了 Claude Code 2.1.341，Codex 是 0.174。通过的有：REALG7、两边的 REALKEEP、两边的 REALBGAGENT、REALDISPATCH、两边作译者的 TRANSLATE、两边的 REALUSAGE（`agents=4 windows=6`，场景先切到“额度”部分），以及 REALPROBE（现在按 `YCODE_PROBE` 的 id 探测，档案也行：`ocgo-codex` 4 个模型 6 档，`ocgo-claude` 3 个模型 5 档）。REALBG 只在 Anthropic 的模型上有意义，GLM 不按要求传 `timeout`。macOS 上 REALKEEP 两次：Claude Code（haiku）`model=haiku`，`ocgo-claude` `model=glm-5.3-flash`，原来是 `opus`。
- **跑真实 agent 自测要注意**：`YCODE_SELFTEST_TRANSLATE` 要数据目录里有 `mock-claude`（它负责写要翻译的回复），每次用新目录，否则会找到上次留下的同名线程。经 Git for Windows 的 bash 传给原生程序的环境变量，值像 POSIX 路径的会被 MSYS 改写成 `C:/Program Files/Git/...`，要原样传就用 `MSYS2_ENV_CONV_EXCL=<变量名>`。

### 偶发的失败（macOS）

- 发布前收尾（清单第 5 项）的全量（2026-12-31，分支 `ycode/ycode-iphone-629`，`JOBS=4`，约 27 分钟）：最后一遍 654 过、0 败、0 跳过，`ycode_winwatch` 看了 29708 次，屏幕上什么也没出现。在它之前的几遍每次败一到三个场景，每次不一样，逐条查过：
  - 两个是产品的错，忙的时候才碰得到：几个仓库同时提交，少提交一个文件（`strtok`，见下面第 1b 步那条）；bot 搬回来，它的页面先打开，随后恢复的窗口状态把它盖住（`botmove.c` 现在等 `ui_session_held` 过去再打开；同样的负载下改前 12 遍败 5 遍，改后 12 遍都过）。
  - 测试判断得太早：ASKLONG（量尺寸前固定等 1 秒）、TREEDND（文件已在盘上，窗口还没收到回复）、BOTSKILL（三条提示不在同一帧）、BOTMOVE（文件比名册晚到）。都改成等到了再看。
  - “经平台重连”要求 libnpf 自己的下次重试至少还有 1 秒，而它是随机的。改成比：重连用的时间短于它还剩的时间。
  - 服务器的 “the core's memory does not grow with it”：涨的是 ASan 留着没还的。发布构建传 800 MB，前后 45 → 35 MB。这一部分的 core 现在让 ASan 及时还（`exec-check.sh`），200 MB 涨 30 MB 左右，原来 70–140 MB，上限 120 MB 没动。
  - LOOKLATER、BOTASK、“主机的构建下载”各败过一次，都在另一个会话也跑全量、还在录视频的那两分钟里；单独重跑都过，前两个的上限放宽到 40 秒。
- 第 30 批第 1b 步（清单和它的界面）的全量（2026-12-28，分支 `ycode/lead-list-30-496`，约 18 分钟）：633 过、2 跳过（没有 `yremote-lab`）、4 败。后半段别的会话在跑模拟器和编译，负载到 199；`ONLY=12,16,19,35` 重跑全过，`ONLY=37,39`（清单的两组）用补完最后几处的程序也全过。逐条查过：
  - PARKFULL（`parkfull missing i=0 dirty=0`，12-10、12-13 也是它）：不是负载的偶发，是一个真的漏口，忙的时候才碰得到。让 core 慢 0.3 秒回 `RK_BACKUP` 就每次都败。12-28 修了（`park.c` 的 `evict_doc` 写完备份就忘掉旧的回答），场景从此一直带着 `YCODE_TEST_BACKUP_SLOW_MS=300` 跑，旧代码 3 次全败。
  - “a project group's changes committed at once”（`made=0`）：第一次点提交，一个仓库没提交成，再点一次就成了。单独跑 24 次（负载最高 343）没再出现，当时原因不知道；12-31 找到了：`yc_git_commit` 用 `strtok` 拆文件列表，它的位置整个进程只有一份，几个仓库在线程池里同时提交时互相拿走对方的文件名，少提交一个文件。换成 `core/parts.h` 的 `yc_next_part`（位置归调用的人），`tools/check-deps.sh` 不让 `src/core` 再用 `strtok`。
  - RESTARTAUTO（socket 的 automations' runs cut off by a killed core）：两个运行 30 秒里没都等到审批，和以前几次一样。12-31 又败，这次看清了一种原因：忙的时候 core 2 秒里没应答，窗口按设计在进程内跑 core，场景杀的不是窗口用的那个，后面全部等满。改了：要独立 core 的场景等它 60 秒（`YCODE_CORE_WAIT`）；窗口还是在进程内跑时，`sock` 直接说 “not on a core of its own”；场景杀 core 之前先看连接（`selftest.c` 的 `kill_core`），不是独立的 core 就说一句、不再等。另一种原因同一天也查到了：上一个场景的 core 手上还有活（一轮没结束、报告没送到），没有随窗口退出，下一个窗口接上的是它，而它启动时没有 `YCODE_BOT_TICK=1`，60 秒才看一次自动化。凡是靠环境变量改 core 的 socket 场景，开始前先 `core_gone`（等上一个 core 走掉）。
  - RESTARTCHAIN 的 `expired=0`：审批没变成已处理。查下来是产品的错，不是量早了：新 core 的条目版本从 1 数起，窗口把手里条目的版本清成 0，却没清旧的条目页（`RK_PAGE`）；新索引先到、新页晚到时，旧页带着大的旧版本填回去，压住新内容，审批一直停在“等回答”。让页晚 1 秒到，10 次里 5 次出现；12-31 改成换了 core 就丢掉旧页（`model.c` 的 `EV_HELLO`，`ui_res_drop_copies`），10 次里 0 次。
  - GITGEN 和两个窗口（the other window's commit、two windows）：也是接上了没走的旧 core（没有 `YCODE_TEXT_CMD`），12-31 加了 `core_gone`。TERMATTACH 的 shell 在负载 250 时 8 秒没回，改成 30 秒。
  - DIFFSPLIT（diff: side by side）：打开文件 0.6 秒后就量，忙的时候两栏还没画出来，`split=0`。12-31 改成等到两栏都画出来（最多 20 秒）再截图、再量。
  - 服务器的 “the core's memory does not grow with it”：量的是常驻内存，传 200 MB 前后 59 → 201 MB；安静时重跑是 107 → 192 MB。结尾一样，是系统内存紧、把 core 的页压缩掉了，起点被压低。
  - 同一天的基准（Release，和 12-25 的构建 `t489-27` 轮着量了五遍，机器忙）：长对话滚动 p95 0.5–2.4 ms（那个构建 0.6–2.4）、打开 1 万条的会话 35 ms、会话列表 0.35–1.6 ms（0.35–1.5）、工具调用 0.2–0.3 ms，分不出差别，都在预算内。体积超：安装包 13.3 MB，预算 12，12-25 是 12.9（用户 12-28 把预算调到 14）。
- 第 29 批（bot 补全）的全量（2026-12-25，分支 `ycode/bot-reach-29-489`，`JOBS=5`）：608 过、0 败、2 跳过，约 20 分钟。同一次的基准只有体积超：12.9 MB，预算 12；12-24 的 master 是 12.55 MB。Android 调试版要 `JAVA_HOME` 指向 JDK 21。
- 第 21 批（bot 重做）合进 0.10.0 之后的全量（2026-12-23，分支 `ycode/bot-21`）：434 过、3 败。手动的 BOTWATCH、BOTMEET 没登记（已登记）；RESTARTAUTO 靠“卡在等批准”时杀 core，bot 默认完全访问以后不再卡住（场景里改成“要问”）；“a README's HTML” 没等到图片（同时另有一个会话在跑全量），`ONLY=5,10` 重跑全过，按负载下偶发记。同一次的基准：`start-own` 78–107 ms、打开 1 GB 文件 0.26–2.5 s 都超预算，但同一时刻 master（`c48bfb2a`）的构建也是 84–97 ms、0.56–2.0 s，是机器忙，不是回归；体积 master 11.7 MB、这批 11.9 MB，原来的预算 8 MB 早就超了（第 20 批把它定成 12 MB）。


- 划词翻译这批的全量（2026-12-13，分支 `ycode/select-translate`）：376 过、2 败：“terminal Kitty image”和 PARKFULL（“a full park area loses unsaved edits”，`parkfull missing i=0 dirty=0`；12-10 的全量里也败过）。两项单独各跑 2 次都过，按负载下偶发记。
- 远程这批合进 master 后的全量（2026-12-16）：408 过、1 败：socket 的 “automations' runs cut off by a killed core”（杀掉 core 后等连接断开就超时了：`yc_link_state() != YC_LINK_UP` 等了 15 s，后面两个运行状态也就等不到）。`ONLY=10` 单独重跑，这项和另外三个杀 core 的场景都过；按负载下偶发记（102windev 上单独跑第 10 组时它也败过，见上面 Windows 的记录）。
- 重连这批的全量（2026-12-17，分支 `ycode/reconnect`）：404 过、1 败：组 8 的 “talking to a driven thread”（`back=0`：交还后等了 20 s；Windows 的全量里也是这样败的）。`ONLY=8` 单独跑 2 次都过，按负载下偶发记。worktree 里跑全量时平台那组找不到 `../ycode-platform`（多了两层目录），要设 `YCODE_PLATFORM_BIN`；`ONLY=29` 设上以后整组过。
- 组 24 的 “driven threads”：接管后主会话收不到 “took over” 的报告（`told=0`，等了 20 s），2026-12-02 出现过一次，重跑就过；之前和之后的几次都过。**12-25 查清、改了**：报告每次都到（库里都有），是场景在看没显示在屏幕上的主会话，条目只发给正在看它的窗口（`YC_AUD_WATCHERS`），看不看得到靠运气。现在先切到主会话再等，改完 8 份同时跑都过（改之前 18 次败 7 次）。
- **组 24 的 “dispatch”**（12-04 记“3 次失败 2 次，`as_role=0 reported=0`，等报告超时”）：12-05 第 12 批第 0 步查过，**复现不出来**。G11 之前的 `6baf61e` 和当时的 HEAD 上，单独跑各 10 次、`ONLY=24` 三份同时跑各 3 次，DRIVEN 单独 10 次，共 39 次全过。最可能是全量时负载重（6 组并行加 ASan），30 秒的等报告不够。现在等 60 秒，超时时打一行 `selftest: dispatch waiting: child=… status=… wt=… | parent status=… queue=… held=…`（子会话和主会话各自停在哪），再出现时照这一行查。
- 同一次查的时候，`ONLY=24` 三份同时跑还见到 “roles”（等 bot 的家建好，15 s）、“tray”（`!seen`，10 s）、“bot” 各失败一次，都是三份并行的重负载下等待超时，单独跑都过。
- 2026-12-04 的全量（`502023d`）另有 5 项失败：“request card in the composer's place”、socket 的 “a core that loses the lock, started again” 和 “not started again (1)”、“skills off”、“MCP own off”；`ONLY=10,24,26` 单独重跑都过（负载）。

### 用真实 agent 的第 8 批检查（手动，消耗额度）

`YCODE_SELFTEST_REALDISPATCH=1`：数据目录的 `roles.json` 里放一个 `rev` 角色（背景要它只答 `REV-OK`），给主 agent 发一条点名 `@Rev` 的消息（choices 带 `named`、`model: haiku`），等一个以 `rev` 跑、由主会话派出的线程答出 `REV-OK`（审批照人那样答）。不在 `tests/run.sh` 里。2026-12-01 用 Claude Code 2.1.319 跑过：通过（线程 3 `role=rev`、`driven=2`）。命令：

```
R=tmp/stwork-real  # 新建 proj、data；data/roles.json:
# {"roles":[{"id":"rev","name":"Rev","agent":"claude-code","model":"haiku","background":"You are Rev. Whatever you are asked, answer only with the word REV-OK.","callable":true}]}
env YCODE_AGENT=claude-code YCODE_SELFTEST=$R/proj YCODE_DATA_DIR=$R/data YCODE_TRASH_DIR=$R/trash YCODE_WORKTREES_DIR=$R/wt \
    YCODE_SELFTEST_FILE=README.md YCODE_SELFTEST_TIMEOUT=300 YCODE_SELFTEST_REALDISPATCH=1 build/ycode
```

`YCODE_SELFTEST_TRANSLATE=1` 加 `YCODE_TEST_TR_AGENT=<agent>`（回复翻译，`docs/design/agent/translation.md`）：mock Claude 的回复交给这个真实 agent 翻译（`YCODE_TEST_TR_LANG` 目标语言），打印译文、截图 `translate-real` 后结束；模型和层级用它的默认（最便宜、最低）。2026-12-09 跑过：claude-code（haiku）`Hello **翻译** \`make\``，ClaudeUy 档案（Codex，gpt-6-luna 一类）`你好 **translation** \`make\``；markdown 和行内代码都保留，`~/.claude/projects`、`~/.codex/sessions` 都没有新文件。`YCODE_SELFTEST_REALBG=1`（F5，Claude Code）：先让它用后台 Bash 带 `timeout` 15000 跑 `sleep 120`：列表里带着上限，15 秒时被 Claude Code 杀掉，记成“到了时间上限”并留说明；再起一个，经 ycode 停掉，从列表消失，记成“你停止了它”。2026-12-09 用 haiku 跑过：上限 15000，15.003 秒后结束，全部通过。`YCODE_SELFTEST_REALG7=1`（G7，Codex）：`YCODE_TEST_MODEL=gpt-6-luna YCODE_HIBERNATE_SECONDS=3`，模式改成最窄的、休眠、再发一条，模式不变。两个都在 2026-12-02 跑过，通过。`YCODE_SELFTEST_REALUSAGE=1`（F11）：`YCODE_AGENT` 是 claude-code 或 codex-cli、`YCODE_TEST_MODEL` 是便宜的模型，回一句“ok”后打开设置的用量页，等它的窗口出来（截图 `real-usage`）。2026-12-02：Claude Code（haiku）显示 5 小时 13%、每周 33% 和重置时间，和状态栏一致；这台机器的 Codex 是 API key 登录，`account/rateLimits/read` 报 “chatgpt authentication required”，页上照实写“还没有报告（API key 没有额度）”。注意新建的数据目录第一次启动会先跑默认的自测流程（也用真实 agent 发一轮），所以先用带 mock 的跑一次再 REUSE。同一场景用 `YCODE_AGENT=omp YCODE_TEST_MODEL=gpt-6-luna` 跑过一轮（2026-12-02，改了 ACP 的读缓冲 K8 之后）：经 ACP 回了“ok”，线程记着 `{"model":"gpt-6-luna","thinking":"xhigh"}`（xhigh 是 omp 自己的默认）。`YCODE_SELFTEST_REALBGAGENT=1`（G11，claude-code 或 codex-cli）：让主 agent 把一个跑 `sleep 25` 的子 agent 放到后台、马上结束这一轮；断言主轮结束时那一行仍是运行中，之后它结束（行完成、用时是它自己的），并记下 agent 有没有自己再开一轮。2026-12-04 跑过：Claude Code 2.1.319（haiku、low）`ran_on=1 unasked=1 done=1`，子 agent 结束后 CLI 自己开了一轮，会话显示运行中；Codex 0.172（gpt-6-luna、low）`ran_on=1 unasked=0 done=1`，行跑了 32 s 后完成，Codex 没有自己再开一轮（它不这么做）。真实场景的线程选项一律用 `real_options()`：`YCODE_TEST_MODEL`，思考层级 `YCODE_TEST_EFFORT`，不设时取最低（Claude/Codex 的 `thought_level` 为 `low`，omp 的 `thinking` 为 `off`）；同日用它跑了 omp 的 REALUSAGE（gpt-6-luna），线程记着 `"thinking":"off"`。截图目录要先建好，否则不写截图。`YCODE_SELFTEST_REALPROBE=1`（能力目录的探测，不发消息、不调模型；按 `YCODE_PROBE` 里的 agent 逐个探测，最多 4 个，默认 `claude-code,codex-cli`，都没在这个数据目录跑过）：每个草稿各自等到模型和思考强度（截图 `real-probe-<id>`）。带 `models` 的档案不探测，显示的是它自己的列表，思考强度最多等 5 s，不强求。2026-12-05 跑过：Claude Code 2.1.319 14 个模型、5 档，默认 medium（`get_settings`），`~/.claude/projects` 没有多出会话目录；Codex 0.172（自定义 provider）11 个模型、6 档，默认是 `config.toml` 的 gpt-6-sol / medium（探测读 `config/read`，不用 `model/list` 的 `isDefault`）。`YCODE_SELFTEST_REALMCPHTTP=1`：`YCODE_TEST_MCP_URL` 指向一个真的 MCP HTTP 服务器，库里加一个、测试连接、删掉（截图 `real-mcp-http`）；本机可以用 npx 缓存里官方 SDK 的 Streamable HTTP 传输起一个（2026-12-02：SSE 和 JSON 两种回答都过）。

真实 Codex 在这台机器上：默认档案（`~/.codex`）的供应商 12-05 对所有模型都回 429；第二个档案 `~/.codex-yu1`（ycode 里的 “yu1”，`codex-cli-2`）是 ChatGPT 登录、能用，J50 的验证用的就是它（`CODEX_HOME=/Users/yux/.codex-yu1`）。

- 2026-12-05 第 4 步再跑 REALKEEP（末尾多打 `spent`）：Codex 用 `yu1` 档案（数据目录的 `agents.json` 加 `{"id":"codex-yu1","base":"codex-cli","home":"/Users/yux/.codex-yu1"}`）这次模型答了，模式和模型都保持，J59 在真实 Codex 上完整通过。omp（`openai-codex/gpt-5.6-luna`）`kept=0`：用一个记录 ACP 往来的包装（把 `omp acp` 包一层、两个方向逐行写进数据目录的 `acp-trace.txt`，不改 ycode）看到，重启后 ycode 照样把 `plan` 设了回去（omp 的 `session/resume` 会把模式重置成 `default`），是 omp 自己在这一轮里写了计划、提出来、自测按人的方式批准后退出了 plan 模式。所以 J59 对 omp 也成立，REALKEEP 最后比模式这一步不适合“计划被批准就自己退出”的 agent。

**真实 agent 的模型**（12-23）：不设 `YCODE_TEST_MODEL` 时，`selftest.c` 的 `real_options` 按 `YCODE_AGENT` 选最便宜的（Claude 用 haiku，Codex 用 gpt-6-luna，omp 用 openai-codex/gpt-5.6-luna）；别的 agent 或档案要自己设。以前漏设会用 agent 的默认模型，一次 REALKEEP 用了 opus，0.34 美元（haiku 0.10）。

`YCODE_SELFTEST_REALKEEP=1`（J59，第 12 批第 1 步；要 `YCODE_LINK=socket`）：真实 agent、最便宜的模型和最低思考（`real_options`），模式改成最窄的，说一轮后杀掉 core，再说一轮，断言模式和模型都没变。新数据目录先用 mock 跑一次再 REUSE。2026-12-05：Claude Code 2.1.319（haiku）`kept=1`；Codex 0.172（gpt-6-luna）模式和模型 `kept=1`，但两轮都被供应商回了 429（没有模型答复，整次自测记 FAILED）。

- `tools/fuzz.sh` 不带目标名时跑的默认列表里没有 `fuzz_roles`、`fuzz_skillmd`（第 8 批加的，12-05 和 `tests/fuzz/CMakeLists.txt` 对过），`replay` 和 `fuzz.sh 60` 一直跑不到它们；12-05 和新的 `fuzz_msgcard` 一起加进去了（种子 replay 无崩溃）。新加 fuzz target 时两处一起改。

- **测试会往用户的废纸篓里扔东西**（12-05 发现并修了）：`YCODE_TRASH_DIR` 原来只有文件树的删除看，删 bot、删工作树（存储页）、删技能走的 `yb_trash` 不看，所以每次全量都往 `~/.Trash` 里放几个 `bot-1 …`（Daily、Pager、Tray）、`bot-2 …`（Reviewer）、`newone …`（技能）。现在 `yb_trash` 先看这个变量（`os/trash_test.c`）。已经在废纸篓里的那些没有动（12-05 那天就有七十多个，更早的也有），由用户自己决定要不要清。
- `tools/check-cross.sh` 的 Windows 部分有两处不是第 12 批引入的错误：`core/agent/catalog.c` 用了 `time` 没有 `<time.h>`（Windows 上未声明），`ui/test/selftest.c` 的 REALBGAGENT 用了 `setenv`（Windows 没有）。记在这里，没有顺手改。2026-12-10 复查：这两处已经不报了（`catalog.c` 有 `<time.h>`，selftest 的 `setenv` 在 `_WIN32` 分支里）。

- `test_store` 假造的 schema 10 数据库要去掉 11 以后**每一步**加的表和列，否则迁移停在那一步、后面的步骤测不到。12-01 加 `role`（schema 21）时没去掉，此后迁移一直停在 21：stderr 打一行 “could not be brought to 21”，单元测试照样通过。12-05 补齐，并断言迁移完的 `user_version` 等于新建库的版本。以后每加一步 schema，这里同时去掉它加的东西。

Codex 每在一个新文件夹开线程，会自己往 `~/.codex/config.toml` 加一条 `trust_level = "trusted"`（不是 ycode 写的）；用真实 Codex 跑完自测后把临时目录的那条删掉。

## 桌面常驻的自测和环境变量（第 11 批，2026-12-04）

- `YCODE_NO_TRAY=1`：`ycode --core` 不带托盘（纯 core，有 `YC_CORE_LINGER` 空闲退出）。`tests/run.sh` 全局导出它，免得测试在菜单栏里放图标、socket 场景的 core 也照旧随窗口退出（`YCODE_CORE_LINGER=0`）；自测和基准的窗口自己也设它（除非有 `YCODE_TRAY_TEST`），它拉起的 core 继承。
- `YCODE_TRAY_TEST=<文件>`：常驻进程的托盘不建图标，见 `docs/bots.md`；这时它要开的窗口不真的启动，只记 `open: <参数>`。`YCODE_TRAY_NO_REOPEN=1`：窗口异常退出后不自动重开。
- `YCODE_CLIENT_STUCK=<秒>`：core 判“窗口无响应”的两个阈值（没有帧 20 s、事件等了 30 s）都改成它；`YCODE_LINK_PING_MS`：窗口 ping 的间隔（默认 5000）。
- `tests/mock_feishu.py <目录>`：假的飞书（登记应用、令牌、长连接、发消息和卡片、上传下载），自测 BOTFS、BOTFSCARD 用；要它推什么写进 `fs-inbox.jsonl`，收到的在 `fs-sent.jsonl`、`fs-acks.jsonl`。
- `YCODE_CHAN_TEST=1`：多一种只给测试用的渠道（`core/bot/ch_test.c`，对着 `tests/mock_channel.py`）。`YCODE_BOT_TICK=<秒>`：隔多久看一次自动化；`YCODE_RUN_SECS=<秒>`：一次运行的时间上限。bot 的场景和手动的真实 agent 场景（BOTREAL、BOTWATCH、BOTMEET）见 `docs/bots.md` 的“自测”。
- `YCODE_SINGLE_INSTANCE=1`：自测里也做单实例（默认自测不做）。
- 场景（`run.sh` 里 TRAY 后面，组 24）：TRAY（常驻进程的托盘和一个套接字窗口并存）；TRAYLOST（会话在跑时窗口把自己 SIGKILL：菜单出警告和那一行、通知、只自动重开一次；点“重新打开”；再来一个窗口清掉警告并“完全退出”，`core.pid` 的进程不在了）；TRAYHANG（UI 线程卡 4.5 s，托盘先报 `stuck=1` 再报 `stuck=0`）；SINGLE（第一个窗口拿着锁，第二个 `ycode --open-settings` 立刻以 0 退出，第一个收到 `EV_RAISE` 并打开设置）。⌘Q 本身（`cui_app_quit_asked`）没有自测覆盖：隐藏窗口的自测里发不出应用级的退出，走的是同一个 `ui_quit_all`。

## 远程的指标（第 9 批，2026-12-14）

量法（transport.md "指标"）：`tools/remote-shaper.py` 夹在窗口和 SSH bridge 之间（假 ssh 里：`remote-shaper.py --rate 1000 --delay 100 --loss 1 -- <假 ssh>`），1 Mbit/s、往返 200 ms、1% 丢包（按 TCP 的样子：丢一段就晚一个往返，不丢字节）。自测 `YCODE_SELFTEST_REMOTEBENCH=<目标>`（手动，`YCODE_SSH` 指向带 shaper 的假 ssh）：切到环境到第一份数据的时间；终端里 `yes … | head -c 200000000` 输出 4 s 后按 Ctrl-C 再敲一行，到它的回显出现的时间。本机回环上的进程，数字只说明相对差别。

| 情况 | 到第一份数据 | Ctrl-C 到提示符 |
|---|---|---|
| 全开（紧凑帧、zstd、按速率的终端信用） | 440–880 ms | 340–380 ms |
| 终端信用固定 1 MB（`YCODE_TERM_CREDIT_FIXED`，和本机一样） | 465 ms | 3442 ms |
| 不紧凑、不压缩（`YCODE_REMOTE_CAPS=0`） | 439 ms | 393 ms |

- 按速率的终端信用是这里最大的收益（设计的目标是往返 + ≤ 200 ms，即 400 ms 以内）。
- 紧凑帧和 zstd 对这两个时间没有影响（问候很小、终端输出在信用之内）；它们的收益在字节上：切换环境的自测会话里 zstd 在紧凑帧之上压到约 40%，终端回显 1 字节从 77 字节到 12 字节。还没在“流式文字为主”的会话上量字节（设计的“比现在少一个量级”）。
- 第一份数据的时间里包括主机上 core 第一次被 bridge 拉起的时间（800 多 ms 的那次）。
- libnpf 路线的 UDP 限速转发器还没做；平台的中转是本机回环，没有量。

## 远程环境的文件和端口（2026-12-31）

`tests/tools-check.sh`、`tests/rtools-ui-check.sh`（各自说明见 `docs/remote.md` 的“文件和端口”，`tests/run.sh` 第 29 组都跑）。自测 `YCODE_SELFTEST_RTOOLS=<环境的路线>`（`src/ui/test/rtoolstest.c`），`YCODE_RTOOLS_ONLY` 是 `lowered`、`no`、`shots` 时只走那一段，`away` 用于对面真的是另一台电脑。每一份都在自己的临时目录里；整个脚本**同时**跑几份会抢同一个空闲端口，报“端口打不开”，那是测试的，不是产品的。

`YCODE_REMOTE_CAPS=<数>` 让被连的 core 少说几样能力（15：没有文件和端口，当作旧版本）。

## libnpf 的基准：经真实平台的中转（2026-12-16）

自测 `YCODE_SELFTEST_NPFBENCH=<配对链接>`（手动；`YCODE_SELFTEST_PLATFORM` 平台的配置）：按链接配对到平台上的主机，然后三段，每 200 ms 记一次 `ui_env_quality`（应用层往返和 libnpf 的 srtt），打印 `selftest: npfbench <idle|download|upload> path= bytes= seconds= mbps= app_p50/p95/max net_p50/p95/max`：

- 空闲 `YCODE_NPFBENCH_IDLE` 秒（默认 6；设 20 越过平台头 15 s 不限速的窗口）；
- 下载：主机第一个项目里的 `YCODE_NPFBENCH_FILE`（默认 `bench.bin`，`CMD_FETCH_FILE`）；
- 上传：一个 `YCODE_NPFBENCH_UP_MB` MB（默认 16）的随机文件，像拖进远程输入框那样（大块通道上的 `CMD_UPLOAD`），附件出现为止；每段最多 180 s。

libnpf 的 `NPF_TEST_STATS_MS=<毫秒>`（`testhooks.h`）每隔这么久在日志里打一行会话的发送统计（tx/rx、重传、srtt、cwnd、在途、pace、AnLiu 测到的带宽和它的年龄、拥塞状态）；主机上同样设它，`remote-host.log` 里看发送方。

实测（本机 → 香港服务器 ycc.yai.best 上的平台和节点，UDP 中转，空闲往返约 70 ms）：

| 套餐 | 下载 | 上传 | 负载下的往返（应用 p50 / p95，网络 p50） |
|---|---|---|---|
| 不限速（内部套餐 level 90） | 16 MB 5.5 s，24.4 Mbit/s | 16 MB，24.5 Mbit/s | 79 / 95 ms，72 ms |
| Free（头 15 s 不限，之后 128 kbit/s） | 1 MB 70 s，0.12 Mbit/s | 1 MB 68 s，0.12 Mbit/s | 41–113 / 123–176 ms，216–224 ms |

- 不限速时主机作为发送方 13k 个数据报只重传 38 个（0.3 %，都在开头的突发里），往返几乎不涨：AnLiu 在这条线路上没有问题。
- Free 档的限速是平台按分配的令牌桶（突发 2 s、排队最多 250 ms，之后丢）：限速一开始 5 s 里重传 50–60 %（`congested`，仍在交付，不离开 UDP），之后稳在套餐速率上，往返多出排队的约 150 ms。
- 平台随后改了 Free 档的限速（ycode-platform `c910ad0`）：头 15 s 结束时不再一下子降到套餐速率，而是从这一侧最后一秒的速率 10 s 内按比例降下去。跨过这个边界的传输不再被一刀切（16 MB 在不限速和降速期间以 24 Mbit/s 传完；降速尾段里的上传最差 5 s 重传 41 %，原来 55 %）。降速期间的字节照常计费。排队上限试过 500 ms：负载下的往返从约 220 ms 涨到约 400 ms，开头的丢包没变少，所以保留 250 ms。限速开始以后才开始的传输，AnLiu 起步时冲过速率，头 5 s 仍会重传约 55 %，之后稳在套餐速率；这对用户不可见。
- 这组测量找到两个问题，已改：慢的连接 STUCK 时（应答晚于 15 s）三种链接都把发出的命令丢掉，平台环境还因此当成"没连上"切到了离线直连（`env.c` 只在断开或连接中满 15 s 时才切）；core 等上传的 60 s 从读到命令时算，受限速时 1 MB 也传不完（改成从最后收到的字节算）。

## 服务器（SSH，第 22 批，2026-12-23）

`tests/run.sh` 第 35 组：用 docker 起一次性的 `sshd`（没有 docker 就跳过并说明），跑 `tests/ssh/` 下的 `core-check.sh`、`exec-check.sh`、`ui-check.sh`。单独跑、参数和量出来的数字见 `docs/servers.md` 的“测试”。

这一批的全量（12-23，macOS，合进 0.10.0 之后，`JOBS=4`）：532 过、2 败。两个都不是这一批带来的：
- “talking to a driven thread”：测试只看一条消息的第一张卡片，而“接管”和“交还”会合成一条；单独跑时 master 上 10 次也全败。改了测试，25 次全过。
- “the settings page's share code”：OpenCV 有时解不出完好的二维码（用随机分享码试，300 个里 4 个，另一次 400 个里 11 个），链接是对的，再跑就过。

和第 21 批合到一起之后再跑一次全量（12-23，`JOBS=6`）：542 过、1 败，“bot's own automations and questions”的 `woke=0`。这一项本来就不稳：第 21 批自己的构建单独跑 8 次败 6 次，合并后的 8 次败 2 次；还没查。

对话里的 Markdown 和链接这一批的全量（12-23，分支 `ycode/markdown`，`JOBS=6`，同时在编 Release）：539 过、6 败。`ONLY=5,10,26,29,31` 重跑，长审批卡片、主机构建的下载（两项）、手机应用的库都过，按负载下偶发记；剩下的仍是上面那项 `woke=0`。基准：scroll 0.74 ms、chat 2.20 ms、打开 1 万条的会话 35 ms、mdpreview 2.09 ms，都在预算内。顺带改了 MDSELECT：它说“结束后等一秒”，其实从开始等时就计时，有时量到滚到底之前的位置。

## 空间（第 23 批，2026-12-23）

`tests/run.sh` 第 36 组，场景在 `src/ui/test/spacetests.c`：SPACEDOCK、DOCKLIVE、SPACEDRAG、SPACELIST、SPACEMENU 各在 1100×600 和 900×700 跑一次，SPACETIDY 在 1100×600。自己造 40 个项目；拖拽用真实的指针事件。Windows（102windev）上前四个也通过。

- `tests/bench.sh threadlist`（不在默认的一组里）：40 个项目、250 个会话的会话列表，没有空间和三个空间各量一次。Release，每帧 p95 1.31 / 1.33 ms。
- 这一批的全量（12-23，macOS，同时在构建和跑 fuzz）：559 过、2 败，两个都不是这一批带来的，第 31、34 组随后单独重跑都通过：
  - “bot's own automations and questions”的 `woke=0`：上一节说的那个，还没查。
  - “driven threads”的 `told=0`（接管以后，驱动方的会话 20 s 内没有显示“被接管”的那张卡片）：第 34 组单独再跑 4 次败 1 次。在一个数据目录里先跑 DISPATCH、PICKMODEL 再跑 DRIVEN，这一批之前的构建和现在的各 6 次、各败 1 次；只跑 DRIVEN 时两个构建各 12 次都过。12-25 查清、改了，见上面的“偶发的失败”。
- 和 Markdown 那一批合到一起之后再跑一次全量（12-23，机器空闲）：561 过、1 败，还是 `woke=0`。
- 默认的性能项里 `type` 超预算（4.32 ms，预算 4）：和这一批之前的构建交替各跑 4 次，之前 2.68–4.66 ms，现在 2.85–4.47 ms，没有变慢；其余都在预算内。

## 预览里直接编辑 Markdown（第 24 批，2026-12-23）

- `YCODE_SELFTEST_MDLIVE=1`（`tests/run.sh` 第 5 组，场景在 `src/ui/test/mdlivetest.c`）：一张表，每行是起始文字、一串动作（点击、按键、打字、组字、粘贴、选块……）和做完以后应有的文字与光标。输入走真实的事件，剪贴板用测试自己的，不碰系统的。`YCODE_MDLIVE_CASE=<名字,名字>` 只跑这几行（完整的名字），`1/3` 只跑三分之一（几份可以同时跑），都打印每行的结果。
- `YCODE_MDLIVE_TOUR=<列表文件>`：对列表里的每个真实文件放光标、移动、打一个字母、撤销，除了那个字母，其余字节必须不变。`run.sh` 走 `docs/*.md`；手动走过仓库里的 137 个文件，0 处不同。
- `tests/bench.sh mdlive`（不在默认的一组里，`MDLIVE_KINDS` 选文档）：在预览里每帧打一个字母，预算是按键到出帧 4 ms。Release，机器有别的负载，p50 / p95：1 MB、每 1 KB 一个标题 2.56 / 3.31 ms；1 MB、每段一个标题 2.79 / 4.00 ms（最大 20.95）；100 KB 没有标题 0.94 / 1.57 ms；1 MB 没有标题 1.50 / 2.19 ms。
- 82 条在默认窗口、1100×600、900×700 都过；Windows（102windev，MSVC Debug）上 82 条和 `docs/` 的 28 个文件也过。
- 这一批的全量（12-23，macOS，`JOBS=6`，同时在跑 fuzz）：558 过、6 败。许可证清单没重新生成、设置窗口的行数（多了两行）是这一批的，已改，设置窗口单独重跑过；“a project switched to”“a long request's card fits”、`woke=0`、driven 的 `told=0` 第 21、26、31、34 组随后单独重跑都过，后两个是上面说过的不稳定的。`tools/fuzz.sh replay` 全过；`fuzz_wire`、`fuzz_markdown`、ybase 的 `fuzz_mdedit`、`fuzz_mdhtml` 各 60 s 没有崩溃。
- 表格的“+”条在用户的文档里点了没反应（12-23）：预览每节的高度取的是节里 Markdown 的矩形（盒子和它同名），少了节间的 12 px，前面有几节就偏几个 12 px，找最后一行时落空。现在盒子用自己的 id（`md-box-N`）。原来的用例没有标题，测不出来；新加 5 条：有标题、连加、前面几节、中文、滚到远处，“点按钮”也改成按住几帧。共 95 条，默认窗口全过。
- 试用后加了表格旁的按钮和代码块的语言列表，多 8 条，共 90 条，默认窗口全过；新的 8 条在 900×700 也过。第 5 组整组过，`fuzz_mdedit` 60 秒没有崩溃，交叉检查过；`mdlive` 每 1 KB 一个标题的那份 p50 1.40、p95 2.74 ms，`mdpreview` 1.16 ms。这部分没有在 Windows 上跑，也没有再跑全量。
- 真实的输入法要手动试：自测里的组字是直接送的事件，不经过系统的输入法。

## 真机测试：OrbStack 虚拟机（第 9 批，2026-12-14）

`tools/orb-e2e.sh [ssh] [direct] [platform] [docker]`（默认全部）：建 `ycode-e2e-host`、`ycode-e2e-plat`、`ycode-e2e-relay` 三台 Ubuntu 24.04 虚拟机，跑完无论成败都删掉，只碰 `ycode-e2e-*`。要 macOS、OrbStack、旁边的 `ycode-platform` 检出（`YCODE_PLATFORM_SRC`）；没有就跳过。`YCODE_ORB_KEEP=1` 留着虚拟机，`YCODE_ORB_REUSE=1` 在留着的上面再跑（调试）。全新跑一次约 3–4 分钟（Linux 构建在 `tmp/orb-e2e/cache/<构建号>-<未提交改动的哈希>/` 里有缓存时；没有时在虚拟机里编，再加几分钟）。

| 检查 | 怎么做 |
|---|---|
| SSH | 窗口经真 ssh（OrbStack 的 `~/.orbstack/ssh/config`）连 `ycode-e2e-host@orb`：那边没有这个构建，窗口把 `ycoded-linux-arm64`（`YCODE_YCODED_DIR`）传上去装好；切过去、回本机、再切过去，远程文件和终端（`YCODE_SELFTEST_ENVSWITCH`） |
| SSH 断开 | 同一个环境再连上（`YCODE_SELFTEST_ENVGO_DROP`：连上后写一个标记文件），脚本在主机上杀掉 bridge；窗口看到断开、自己再连上。OrbStack 的 ssh 不经虚拟机的 eth0，所以断的是会话、不是网络 |
| 直连 | 主机 `ycoded remote enable`，窗口切到 `direct:<虚拟机 IP>:47391:<密钥>` |
| 直连断网 | 主机的 eth0 上丢掉这个 UDP 端口 40 s（25 s 正卡在会话超时的边上，有时不断）：会话超时，网络回来后自己再连上 |
| 平台的一键安装 | 这台 Mac 用平台仓库的 `deploy/build-release.sh` 做一个发布（这次运行生成的 Ed25519 密钥签 `SHA256SUMS`），用 `python3 -m http.server` 在 `host.orb.internal` 上给出去；平台那台虚拟机 `curl …/install.sh \| sh -s -- --public … --cert … --key … --admin …`：装成 systemd 服务、第一个管理员（口令从安装输出里取）。证书是这次生成的 CA 签的（主机和中转服务器信任这个 CA，就像真域名的证书：Linux 上 `core/net` 是 curl） |
| 改过的发布被拒 | 同一个发布里换掉 arm64 的程序、重算 `SHA256SUMS`、留着原来的签名：安装脚本说签名对不上，什么都没装 |
| 重新生成安装命令 | 控制台接口给加入了的中转服务器重新生成：新的 Linux 那一行和原来不同，在同一台机器上跑：装在原来的服务上、再次加入 |
| 中转服务器的一键安装 | 控制台接口加一个中转服务器，返回的 Linux 那一行（从平台自己取脚本和程序，公网地址经 `/api/whoami`）在另一台虚拟机上跑：`ycode-relay` 服务加入平台 |
| 容器 | 这台 Mac 的 Docker（OrbStack 的）：`docker build` 平台仓库、`YCP_PUBLIC`/`YCP_DEV_TLS`/`YCP_ADMIN` 起一个容器，第一次启动日志里有管理员口令、能登录，重启后不再造管理员；容器、它自己的卷和镜像删掉 |
| NAT 后的主机，浏览器登录 | 主机里的网络命名空间 `nat1`（10.77.0.2）经 eth0 做地址转换，什么都回不到它；那里的 core 用自己的硬件（`YCODE_NPF_HW_INFO`）、不经 systemd（`YCODE_NO_SYSTEMD_RUN`，否则 core 跑到命名空间外面）。`ycoded remote link` 打印网页，脚本用平台的接口以用户身份允许 |
| 中转节点的测量 | NAT 后的那台主机测到中转服务器（`remote/nodes.json` 里有延迟、不是全丢）；用户的 `/api/nodes` 有这台电脑测到的 |
| 中转节点的选择 | NAT 后的主机 `ycoded remote relay <中转服务器>`：`nodes.json` 的选择是它、`pref_by` 是这台电脑；网页的接口改不了（不是 200）；同一台机器上账号的第二台电脑（`c2data`，自己的硬件）`remote relay auto`：一分钟内主机跟上，`pref_by` 是那台电脑、`pref_prev` 是原来的 |
| 经平台、经中转服务器 | 那台主机给分享链接，窗口配对、切过去；平台 `--relay-capacity 0`，通话记录的 `node` 是中转服务器的编号 |

窗口一侧带 `YCODE_NPF_NO_BYPASS=1`：这台 Mac 有 VPN 占着默认路由时，libnpf 会绑到物理网卡，到不了虚拟机网桥（`docs/known-issues.md`）。虚拟机和 Mac 同架构（arm64），网络是虚拟的：真实 Wi‑Fi、跨运营商的 NAT、Windows 不在这里。打洞也不在这里测：平台仓库有自己的 NAT 实验环境（`e2e/natlab/run.sh`，第 16 批）。
