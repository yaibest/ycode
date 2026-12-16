# 官网的截图和视频

官网的设计、素材清单和取舍在 `research/ycode-官网设计.html`（第 7、8、13 节，本地）。这里是实现说明：演示环境怎么搭、镜头怎么写、录制模式怎么工作。代码在 `tools/site/` 和 `src/ui/test/`（`record.c`、`scenes.c`）。

## 一条命令

```sh
cmake --build build-rel -j8
tools/site/media.py                      # 全部镜头，中英两种语言；--only layout-c,long-scroll 只跑几个；--force 不管有没有变都重拍
tools/site/media.py --publish            # 网站用的文件和 media.json（tmp/site-media/web）
tools/site/publish-media.sh              # 打成 media.tar 传到网站仓库的 GitHub Release “media”，网站构建时取用
```

`media.py` 的做法（2026-12-09 晚，原来串行的 `media.sh` 要 30 分钟）：

- **只拍用得到的**：每个镜头声明要哪些主题（`SCENES` 表），网站只用暗色，亮色只有 `layout-c`（亮暗对比）。
- **演示环境做成工位**：每个工位、每种语言用 `demo-env.sh --root tmp/demo-env/<语言>-w<n>` 建一次，存一份 `.pristine`，每个镜头前用 APFS 克隆（`cp -cR`，瞬间、不占空间）还原；副本就在它被建的那个路径上，里面的绝对路径不用改。6 个工位并行建，约 20 s。
- **分两轮**：先录像，默认一次一段（`--videos`；两段同时时 CPU 被分走，实时性从 93–95% 掉到 84–93%，加上截图同时跑会掉到 66–83%），再截图，6 个并行。
- **跳过没变的**：每个镜头在 `<语言>/<主题>/.keys/<镜头>` 记下输入的哈希（ycode 二进制、`tools/site/` 的演示数据和脚本、`tests/mock_claude.py`、英文的翻译缓存、镜头名、语言、主题），一样就不拍。二进制一变全部重拍。
- 实测：中文 21 个镜头 104 s（录像一次两段）；英文 21 个 180 s（一次一段）。

**输出**：`tmp/site-media/<语言>/<主题>/`：截图 `<名字>.png`（2880×1800），视频 `<镜头>.av1.mp4`（AV1，屏幕内容模式 `scm=1`、crf 44）、`<镜头>.mp4`（H.264 crf 28、`-tune animation`，给不支持 AV1 的浏览器）、海报 `<镜头>.avif` / `.jpg`，都是 1440×900，由 `record.sh` 从管道直接编，不再出 ProRes 母版（`--master` 才出）。

**发布**（`--publish`）：每张截图出 AVIF 800 / 1600 / 2400 宽和一张 1600 宽 JPEG（兜底），视频原样复制，写 `media.json`（每项的文件、字节、尺寸、视频时长），检查预算：视频 AV1 ≤ 400 KB（`long-scroll` 600、`layouts-video` 500：几乎全是运动），1600 宽截图 AVIF ≤ 120 KB；`--strict` 时超了算失败。实测（12-09）：看完全部的一次访问下载约 4.3 MB（每种语言），1600 宽截图平均 60 KB。

**压缩的依据**（12-09 实测，`turn-video` 16 s，SSIM 对母版）：AV1 crf 38 → crf 44 + `scm=1` 从 275 KB 到 185 KB，SSIM 0.9986 → 0.9985；H.264 crf 22 → crf 28 `-tune animation` 从 562 KB 到 185 KB，0.9967 → 0.9950；截图 JPEG q84 227 KB → AVIF crf 30 63 KB，SSIM 0.9981 → 0.9986。

## 宣传片复拍（`tools/site/promo.py`）

这条路径适合剪辑时需要推近的镜头。在 macOS 上用 Python 3、Git 和带 `libx264rgb` 的 FFmpeg，直接从当前构建读取 RGBA 帧。它单独创建临时 HOME、数据库、七个 Git 项目和 mock CLI，不需要导出本地会话或发布官网。

```sh
cmake -S . -B build-promo -DCMAKE_BUILD_TYPE=Release -DYCODE_ASAN=OFF
cmake --build build-promo --target ycode -j8
tools/site/promo.py --scene dock --shots --scale 1  # 快速检查布局
tools/site/promo.py --scene dock                    # 960×640，4 倍，3840×2560
tools/site/promo.py --scene work                    # 1440×900，3 倍，4320×2700
```

- `dock` 从输入框把手展开 Dock，拖动图块重新排序，移到 Shop，点进等待审批的会话并允许一次测试。脚本检查排序、分组卡片、审批和结束状态。`work` 拍输入需求、查看改动和发送行批注，还会截工作台、编辑器、终端和浅色主题。模拟项目里的测试结果来自剧本。
- 默认输出在 `tmp/promo/<场景>/`，内含 60 fps 无损 RGB 的 `.mkv`、原尺寸 PNG、`record.log` 和 `take.json`。清单记录构建所用仓库的 HEAD、尺寸、帧率和截图时已录制的帧数。暂停录制期间的多张截图可共用同一帧号。`--shots` 只出图和日志，默认目录有 `-shots` 后缀。可用 `--bin` 和 `--out` 指定构建和输出位置。
- 镜头在 `src/ui/test/scenes.c`。录像用 CUI 固定帧时钟驱动指针，软件渲染慢时会延长拍摄耗时。后台任务仍用实际时间，卡片计时和回复出现的瞬间可能略有变化。剪辑时用原始素材，确保裁切区域的物理像素宽度不低于画面中的显示宽度。

## 演示环境（`tools/site/demo-env.sh`）

在 `tmp/demo-env/` 搭一个自己的 HOME，每次重建：

- `home/.ycode/`：`demo-export.py` 从真实数据目录导出的 ycode 会话（白名单 `tools/site/demo-threads.json`），加上导出报告 `home/export-report.html`。
- `home/code/ycode`：本仓库在 HEAD 的克隆（去掉 remote，作者 demo），加上白名单会话的检查点 ref（`refs/ycode/<ns>/checkpoints/<thread>/*`），检查点和逐轮 diff 能用。
- `home/code/<名字>`：6 个合成的小项目（TS、Rust、Go、Python、Swift、文档），给 Dock 和多项目用。
- `bin/`：`claude`、`codex`、`omp`、`agy`、`opencode` 是 `tests/mock_*.py` 的外壳，名字和真的一样，所以界面显示真名和标志，但不可能调到真实 agent。`claude` 的模型列表由 `MOCK_CLAUDE_MODELS`（JSON 或文件）给，取导出的 agent 目录里真实 CLI 报过的列表（`claude-models.json`），mock 自称的模型也跟着变（`DEFAULT_MODEL`），界面上不出现 “mock-big”。
- 剧本：`tools/site/demo-scripts.json`（中英两套文字）展平成 `scripts.json`，经 `MOCK_CLAUDE_SCRIPTS` 交给 mock：消息里含某个剧本的 `match` 就按步骤演一轮（思考、流式回答、工具调用并真的写文件、请求批准并等着、失败、用量）。现有剧本：coupon（完整一轮）、running / waiting / error / review（Dock 的四种状态）、annotate（按批注改）、standup（bot）、pnpm（工作树）。
- `home/.claude`、`home/.codex`：`tools/site/demo-usage.py` 造的 90 天会话日志（演示项目、真实模型名），用量页统计它们；启动器带 `YCODE_IMPORT_HOME`（自测模式下不设就不索引）。`cache/models.dev.*` 从真实数据目录拷（公开的价格表），否则费用是 $0。
- `home/.ycode/themes/`：四个原创主题文件（Dusk、Harbor、Paper、Meadow），主题墙用。`syntax` 只认 9 个名字（text、keyword、builtin、string、number、comment、function、decorator、property）。
- `run`：启动器。**一律经它启动**：它用 `env -i` 从空环境起，只给 HOME、PATH（只有 `bin/` 和系统目录）、语言、`YCODE_DATA_DIR`。从 ycode 里启动的进程继承了真实的 `YCODE_DATA_DIR`，不清环境就会连上真实的 core（2026-12-09 试过一次：把真实窗口提到了前面）。

### 导出（`demo-export.py`）

只读源库（SQLite backup API 拍快照）。改写：路径（项目路径 → `~/code/ycode`，HOME → `~`，其他 `/Volumes/…`）、用户名、邮箱、像密钥的串、Winc（→ `upstream`，不碰 `SIGWINCH`）、工作项目名（`XiaoJu`、`sx…` 前缀 → `ac`）、**其他每个项目的名字和文件夹名**（→ 演示项目名；`gpt` 这类普通词和 `bot-N` 不改）。对话正文（人和 agent 的话）里出现这些的会在报告里列出来人工看；选会话的规则是正文里不能有。

带过去的 `ui_state` 只有 agent 目录（时间改成导出时刻，否则过一天会重新探测）、agent 的选项（权限模式改回默认）和“/”命令；会话自己存的权限模式也改回默认（截图里不出现“完全访问”）。不带：`agents.json`、`mcp.json`、`env.cache`、`usage.db`、窗口、设置、额度。工作树会话改成普通会话，时间整体平移到“最新的会话刚更新”。

## 录制模式（`src/ui/test/record.c`）

`YCODE_RECORD=<路径>`：每帧读回（`cui_app_screenshot`）后把 RGBA 原始帧写进这个路径；先原子地写 `<路径>.size`（“宽 高 fps”）。`tools/site/record.sh` 建 FIFO、等 size、起 ffmpeg 读管道，一进两出直接编 AV1 和 H.264（缩到一半），再取最后一帧做海报；`--master` 另出 ProRes HQ。FIFO 的背压保证不丢帧：编码慢了 app 就慢。

- 时间：`cui_app_desc.fixed_dt = 1/fps`（CUI，`docs/cui.md`），每帧 `cui_time` 正好前进一步、帧按这个节拍出。core 和 mock 在别的线程、进程里按真实时间跑，所以录像不是逐字节可复现的；读回足够快时虚拟时钟和真实时钟一致，`yc_now()` 上的约 40 处动画也就对。录完会打印“N 帧、视频 X 秒、实际 Y 秒”：2880×1800、30 fps，ASan 调试构建 98%。
- 指针：读回里没有系统光标，`record.c` 在帧上画一个箭头（3×3 采样抗锯齿，带白边和阴影）和点击的蓝色涟漪，位置取 `cui_mouse_pos`，第一次移动前不画。
- 窗口算作在前台（每帧 `cui_input_focus(true)`），Dock 图块的动画只在窗口在前时跑。
- `YCODE_RECORD_FPS`（默认 30）、`YCODE_RECORD_WAIT=1`（先暂停，镜头准备好后 `ui_record_set(true)`）。窗口尺寸变了就停止并说明。
- UI 线程上写文件是这个测试工具的例外，登记在 `tools/check-deps.sh` 的 R1 例外里。

## 镜头（`src/ui/test/scenes.c`）

`YCODE_SELFTEST=<任意项目> YCODE_SCENE=<名字>`：沿用自测的窗口（隐藏、core 在进程内、无托盘、`YCODE_LANG`、`YCODE_DARK`），不跑自测的步骤，改跑一个镜头。镜头是一组步骤：`S_LAYOUT`、`S_THREAD`、`S_FILE`、`S_SIDEBAR`、`S_READY`、`S_WAIT`、`S_MOVE`（缓动移动指针）、`S_CLICK`、`S_SCROLL`、`S_TYPE`、`S_KEY`、`S_REC`、`S_SHOT`。会话 id 是白名单里的，坐标按 1440×900。

`S_READY` 等到上一帧用到的资源都不在等数据（`ui_res_pending`，`res.c`）持续 0.6 s，最多 20 s，超时打印还在等的键（kind、id、path）并继续。曾经一直等不到：自测的 core 默认不探测 agent（`catalog.c` 的 `may_probe`），`RK_AGENTOPTS` 一直 loading；导出带上 agent 目录后解决。

另有步骤：`S_NEW`（在某个项目里开会话并发出第一条消息，`CMD_NEW_THREAD` 的 s2）、`S_PICK`、`S_PROJECT`、`S_IDLE`（等这一轮结束）、`S_ASKED`（等请求批准）、`S_ALLOW`、`S_PREF`、`S_THEME`、`S_SETTINGS`、`S_TERM`、`S_VIEW`、`S_MODE`、`S_BOT`、`S_AUTOMATION`、`S_NOTE`、`S_NOTES_SEND`。步骤里的文字分中英（`.m`、`.me`），按 `YCODE_LANG` 取。

镜头（`media.py` 的 `SCENES`）：

| 镜头 | 出什么 |
|---|---|
| `layout-a` / `layout-c` / `layout-bench` | 三种布局的整窗截图 |
| `turn-video` | 视频：输入需求 → 流式回答 → 工具调用 → 批准 → 测试通过；截图 `turn-asked`、`turn-done` |
| `dock-video` / `dock-bottom-video` | 视频：四个项目分别在运行、等你、出错、待验收；侧边 Dock 的悬停卡片、点进等你的会话；底部 Dock 的放大；截图 `dock-card`、`dock-waiting`、`dock-bottom` |
| `checkpoint-video` | 视频：从一轮的“更改”打开这一轮的 diff，指向“回到这里”；截图 `turn-diff` |
| `annotate-video` | 视频：在 diff 上写批注、发给 agent、它按批注修改；截图 `annotate`、`annotate-done` |
| `layouts-video`、`long-scroll` | 视频：三种布局轮换；1,212 条的会话来回快速滚动 |
| `worktree` | 截图：在工作树里做完的会话（分支标签）、设置里的工作树列表 |
| `editor`、`terminal`、`git` | 截图：Markdown + Mermaid 预览、分屏；终端里的 git log；Git 视图（一轮留下的改动） |
| `palette`、`settings`、`search`、`usage`、`bot` | 截图：命令面板、设置、会话搜索、用量页（月视图）、bot 页 |
| `themes` | 六张主题截图，`media.py` 拼成 `themes-wall.png` |

新镜头加进 `scenes.c` 的 `SCENES[]`，再加进 `media.py` 的 `SCENES`（是不是视频、要哪些主题）。每个镜头从干净的演示环境开始，镜头之间互不影响。坐标是按 1440×900 量的（截图里找到位置再写），布局或界面改了要重新量。英文的标签宽度不同，按钮位置会变：`S_MOVE` 的 `.xe` 是英文界面下的 x（用量页的“月”就是这样）。原型页（`research/site-prototype/`，本地）用 `tools/site/prototype-assets.sh --lang zh|en` 取素材，英文页由那里的 `build-en.py` 从中文页按对照表生成。

## 英文版

`tools/site/demo-translate.py <中文导出的 state.sqlite>`：把含中文的用户消息和 agent 回复（kind 1、2）分批交给本机的 Claude Code（`claude -p --model haiku --effort low`，在临时目录里跑），结果按原文的 SHA-1 存进 `tmp/site-cache/translations.json`，已有的不再发。`demo-export.py --lang en` 按改写后正文的哈希取英文。思考和工具输出（默认折叠）不翻。2026-12-09：403 条、约 18 万字，31 个请求。

## 注意

- 编辑器镜头避开文件头写着出处的翻译文件，以及注释里有工作项目名的 `src/ui/views/dock.c`（第 45–46 行的例子）。
- 编辑器的行内 blame 显示真实的提交作者。

## README 的截图

`README.md`（英文）和 `README.zh-CN.md`（中文）用 `docs/images/readme/<镜头>.<en|zh>.jpg`：暗色主题的 `turn-diff`、`dock-waiting`、`annotate`、`layout-a`、`themes-wall`，从 `media.py` 的输出转成 1800 宽、质量 80 的 JPEG（每张 120–440 KB，十张共 2.4 MB）。镜头改了以后重新生成：

```sh
for L in en zh; do for f in turn-diff dock-waiting annotate layout-a themes-wall; do
  sips -s format jpeg -s formatOptions 80 -Z 1800 tmp/site-media/$L/dark/$f.png --out docs/images/readme/$f.$L.jpg
done; done
```

`layout-a` 的编辑器行内 blame 显示真实的提交作者（见下面的“注意”）。

## 网站

网站在单独的仓库 `ycode-site`（Hugo + Pagefind，中英两套：`/` 英文、`/zh/` 中文），设计和取舍见 `research/ycode-官网工程化.html`。它从这里取三样：`changelog/<版本>.<en|zh>.md`（更新日志的源头，写法见 `changelog/README.md`）、`README.md` 的致谢节和 `NOTICE`、`THIRD-PARTY-LICENSES.txt`（致谢与许可证页），以及素材（`publish-media.sh` 放到网站仓库的 Release “media” 上的 `media.tar`，和网页一起部署到 Cloudflare Pages，不另用存储）。

## CI/CD

| 流水线 | 何时 | 做什么 |
|---|---|---|
| ycode `ci.yml` | 推送、PR | macOS 和 Linux 编译（ASan）、单元测试、`check-deps`；Windows 用 MinGW 交叉编译并打安装包 |
| ycode `release.yml` | 推 `v*` 标签（手动运行只打包、不发布） | 先查标签和 `CMakeLists.txt` 的版本一致、有 `changelog/<版本>.{en,zh}.md`；三平台打包（macOS 有证书时签名、公证；Windows 在 Ubuntu 上交叉编译；Linux x64、arm64 各在原生机器的 Docker 里，glibc 2.28）；`SHA256SUMS`；GitHub Release（0.x 标成预发布，说明取英文更新日志）；通知网站仓库重建 |
| ycode-site `site.yml` | 推送 main、PR（预览地址）、发版通知、每天、手动 | 取 ycode 的更新日志、最新 Release、`media.tar`，`scripts/ci-build.sh`（和本机同一个），部署到 Pages（项目第一次自动建） |

上线一次性的设置（建仓库、推送、Cloudflare 账号和 token、secrets、变量、发布素材、第一次部署）：`tools/site/setup-cicd.sh`，一步步带着做。本地验证过（12-10）：`actionlint` 三个流水线无问题；Windows 交叉打包（setup.exe 3.9 MB）、Linux arm64 的 Docker 打包（修了镜像缺 git，单元测试里检查点的 22 项因此失败）、macOS 打包（`YCode.app`）、`SHA256SUMS` 和发布说明的提取、网站按 CI 的路子用 `media.tar` 构建（393 个文件、36 MB，在 Pages 的单文件 25 MB、两万个文件限制内）。没在 GitHub 上跑过。
