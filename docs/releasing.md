# 发版和应用内更新

要发版就照 `docs/release-runbook.md` 一步步做；这里是机制。设计和取舍在 `research/ycode-发布与更新设计.html`（2026-12-10，用户已定的几项写在它开头）。这里写怎么发、发出去以后发生什么、代码在哪里。

## 版本号

- `CMakeLists.txt` 的 `project(ycode VERSION X.Y.Z)` 加上 `set(YCODE_PRERELEASE "")`：空是正式版，`beta.1` 这样的是预览版（`0.3.0-beta.1`）。`tools/version.sh` 读出来（`--number` 只要 `X.Y.Z`，给 Info.plist 和 Windows 的版本资源；`--pkg` 给 deb/rpm，写成 `0.3.0~beta.1`，排在正式版前面）。打包脚本、`release.yml`、`release.sh` 都只经它取版本。
- 程序里的版本是 `YCODE_VERSION_TEXT`（完整的那个）。比较用 `base/version.c`（SemVer 2.0.0 的顺序：`1.0.0-beta.2 < 1.0.0-beta.11 < 1.0.0`），有单测和 fuzz。
- 预览版的更新日志就是它对应正式版的那两份 `changelog/X.Y.Z.{en,zh}.md`（`released: false`）。

## 发一个版本

1. `changelog/X.Y.Z.en.md` 和 `.zh.md` 写好（给用户看的，见 `changelog/README.md`），提交，推送，master 和 origin 一致、工作区干净。
2. `tools/release.sh X.Y.Z`（预览版 `X.Y.Z-beta.N`，可以加 `--quick`）：
   - 共享库（最先查，预览版也一样，和 YRemote 同一条规矩）：`tools/check-lib-tags.sh` 查 ybase、ykit、yagent、libyremote、yremote-kit 钉的提交带 annotated tag `vX.Y.Z`，`X.Y.Z` 等于那个提交里头文件的版本，库的 origin 上也有；`tools/sub.sh check` 查所有 submodule 的提交已经在远端（CUI 和 libnpf 是 fork，只查这一条）。不满足的一次列全，带上打 tag 的命令，什么都没构建就停下。两个脚本都可以单独跑，不改东西；
   - 检查：在 master 或 `release/X.Y`、干净、和 origin 一致、tag 不存在、版本比上一个 tag 大、两份日志都在；
   - 闸门：Debug+ASan 构建和单测、`check-deps.sh`、第三方许可证、fuzz 种子回放、全量 `tests/run.sh`（`--quick` 不跑这一项）；
   - 改版本号，正式版把日志的 `released` 改成 true、日期改成今天；提交 “Release X.Y.Z”，打带注释的 tag；**问一句**再推送。
3. tag 触发 `.github/workflows/release.yml`，之后**全部自动**：三平台出包（macOS 多一个 `ycode-X.Y.Z-macos-arm64.zip`，是应用内更新下载的）、`tools/update-manifest.py` 写 `update.json`、minisign 签 `update.json` 和 `SHA256SUMS`、**直接发布** Release（预览版标 prerelease，正式版标 latest），再通知网站重建：下载页换新，`/update/stable.json`（或 `preview.json`）换成这一版的清单，应用下一次检查时就看到了。tag 推上去十几分钟后完成。
4. 用 `GITHUB_TOKEN` 建的 Release 不会触发别的 workflow，所以通知网站在 `release.yml` 里做；`publish.yml` 只管手动发布的（见下）和手动重跑（`gh workflow run publish.yml`）。`SITE_DISPATCH_TOKEN` 读出来先去掉空白（2026-12-10 粘贴进去的换行让 Authorization 头无效，发 0.2.0 时网站没收到通知）。
5. 想先装一遍再放出去：仓库变量 `RELEASE_DRAFT=true`，Release 就建成草稿，装好试过后在 GitHub 上发布，`publish.yml` 通知网站。自动发布前的闸门是 `tools/release.sh` 的本机全量测试和 CI 的构建。
6. 发出去 24 小时内看 issue。

坏版本：`tools/release.sh --pull X.Y.Z` 把它改回草稿并让网站重建，两个清单回到它之前的版本。已经装上的人不会被降级（应用只接受比自己新的），修复版照常发。

## 签名

- **更新清单**用 minisign（Ed25519，预哈希的 “ED” 格式）。私钥是用户生成的（`minisign -G -E`，带口令），只在 GitHub secrets `UPDATE_SIGNING_KEY`（`.key` 文件的内容）和 `UPDATE_SIGNING_PASSWORD` 里，另有离线备份。公钥（`.pub` 的第二行）编进程序：`core/update/manifest.h` 的 `YC_UPD_PUBKEY`（钥匙 id `3204B78DEADCCE27`，2026-12-10 生成）。**注意 minisign 2.0 默认生成 SLH-DSA 钥匙（`U0x` 开头），必须加 `-E`**；程序只认 Ed25519（`RW` 开头）。没有这两个 secret 时 release.yml 不出清单，应用就不会提示这个版本。
- CI 里用 minisign 2.0.1 官方的 Linux 构建（按写下时的 SHA-256 校验后才用），口令从 stdin 喂。
- `SHA256SUMS.minisig` 给手动下载的人校验（下载页写命令）。
- macOS 的 Developer ID 签名和公证：2026-12-11 起启用。证书 `Developer ID Application: xiaoxiang Li (K3A8GL65N8)`（G2 Sub-CA；p12 和 CSR 有离线备份），secrets：`MACOS_CERT_P12`（p12 的 base64）、`MACOS_CERT_PASSWORD`、`MACOS_SIGN_ID`、`APPLE_ID`、`APPLE_TEAM_ID`、`APPLE_APP_PASSWORD`（App 专用密码，公证用）。本机：`xcrun notarytool store-credentials ycode-notary …` 一次，之后 `YCODE_SIGN_ID=… YCODE_NOTARY_PROFILE=ycode-notary tools/package-macos.sh --dmg --zip`，产物在 `build-release/`；检查 `spctl -a -vvv -t install <dmg>` 应为 `source=Notarized Developer ID`。应用内更新要求新旧版本同一团队，所以之后一直用这个 Team 的证书（证书过期就续一张）。Windows 不签名（用户定的），SmartScreen 的首次提示写在下载页；应用内更新下载的安装包没有 Mark-of-the-Web，不弹。
- **Android 应用**（`apps/android`，2026-12-18 加进 `release.yml` 的 `android` 任务）：版本跟 `CMakeLists.txt` 走（`versionName` 就是 `tools/version.sh` 的；`versionCode` 是 `X*1000000 + Y*10000 + Z*100`，正式版加 99、预览版 `beta.N` 加 N，所以预览版排在它的正式版前面，`app/build.gradle.kts` 算）。签名用上传密钥：secrets `ANDROID_KEYSTORE`（`.jks` 的 base64）、`ANDROID_KEYSTORE_PASSWORD`、`ANDROID_KEY_ALIAS`、`ANDROID_KEY_PASSWORD`，构建时经环境变量 `YCODE_ANDROID_*` 交给 Gradle；有了它，Release 上多一个 `ycode-X.Y.Z-android.apk`（也在 `SHA256SUMS` 里），没有就照常出别的包，只警告。再有 `PLAY_SERVICE_ACCOUNT_JSON`（Play Console 里有发布权限的服务账号的 JSON），app bundle 由 `r0adkll/upload-google-play`（钉在 v1.1.5 的提交上）传到 Play 的轨道：仓库变量 `PLAY_TRACK`（默认 `internal`）、`PLAY_STATUS`（默认 `completed`；应用还没过审时 Play 只收 `draft`）。Play 应用签名（Play 保管发给用户的签名密钥）开着时，上传密钥丢了可以在 Play Console 换；GitHub 上的 APK 是上传密钥签的，和 Play 装的签名不同，两者不能互相覆盖安装。上传密钥和它的口令要有离线备份。2026-12-18 生成的那把（RSA 4096，别名 `upload`，证书 `CN=YCode, O=yai.best`，SHA-256 `65490b85d63e05235c7ce99435e9ccc0d188dee11b3743d8daab5cf11a51de68`，有效到 2056 年）：`.jks` 在发版机的 `~/.config/ycode-release/android-upload.jks`（0600），口令在登录钥匙串的 “ycode android upload key”；还要另存一份离线备份。

## 应用内更新

代码：`core/update/manifest.c`（纯的：验签和解析，fuzz `fuzz_update`）、`core/update/update.c`（检查、下载、`RK_UPDATE`、`CMD_UPDATE`、退出时安装）、`os/selfupdate_*.c`（解压和换掉 app、启动安装包）、`ui/views/update.c`（对话框、“关于”页）、`ui/main.c` 的 `--apply-update`。

- **检查**：core 启动 1 分钟后查一次，之后每 24 小时（失败的 1 小时后再试）。先 `https://code.yai.best/update/<渠道>.json` 和 `.minisig`，正式版渠道再退到 GitHub 的 `releases/latest/download/update.json`。经 core/net（`docs/network.md`；只要 https，不跟到 http 的重定向；15 秒，清单 64 KB、签名 1 KB 上限），NET 车道上的任务等它（`yb_net_fetch`）。下载同样经 core/net 写进文件（64 MB 上限，暂时性的网络错误重试 3 次）。只带 `User-Agent: ycode/<版本> (<平台>)`。
- **验证顺序**：签名（`ED`、钥匙 id、可信注释的签名）→ 解析（schema 1、版本、渠道、https 地址、64 位十六进制的 SHA-256、大小上限 64 MB、rollout 0–100）→ 预览清单只给预览渠道 → 比当前版本新才算。签名不对的清单一个字节都不往下读。
- **设置**（设置 → 通用 → 更新，core 读）：`update.check`（开）、`update.autoDownload`（**关**，用户定的）、`update.channel`（stable；预览版本身默认 preview）；`update.skip` 是“跳过这个版本”记下的版本。`YCODE_UPDATE=off` 整个关掉。
- **提示**：发现新版弹一次对话框（下载 / 以后再说 / 跳过这个版本），每次运行每个版本一次；开了自动下载并且落在灰度里（`install-id` 的随机数 % 100 < rollout）就直接下载。下完弹“已准备好”（以后再说 / 重启以更新）。设置的“关于”页一直显示状态和对应的按钮。
- **下载**：`<数据目录>/update/<版本>/`，先 `.part`，大小和 SHA-256 对上才改名；只留一份。macOS 解压后 `codesign --verify --deep --strict`，当前 app 有签名团队时新的必须是同一个团队。
- **安装**：只在 core 结束时（完全退出，或“重启以更新”= `CMD_UPDATE` APPLY 再 `CMD_QUIT`）。磁盘上的程序和运行中的不是同一个（`yb_build_id_now`，比如期间手动装了别的）就不装。
  - macOS：把整个 app 复制到 `<数据目录>/update/ycode-apply.app`（APFS 上是克隆，不占空间），运行其中的可执行文件，按 `apply.plan` 以 `--apply-update` 启动；它等 core 的进程结束（最多 20 秒），把旧 app 改名成 `YCode.app.ycode-old`、新的移进来（跨卷用 ditto），成功删掉旧的，失败改回去；要求重启时 `open` 它。日志在 `update/apply.log`。只复制可执行文件不行：用 Developer ID 签名、开了 hardened runtime 的可执行文件，离开它的包（Info.plist 和资源都封在签名里）一运行就被系统杀掉（SIGKILL）；ad hoc 签名时没有这个问题，所以 0.3.0 之前没发现。
  - Windows：以 `/S` 启动下载的安装包，`YCODE_UPDATE_RELAUNCH=1` 时它装完再启动 YCode（`ycode.nsi` 的 `.onInstSuccess`）；它原本就会关掉在跑的 ycode、静默卸载旧版；桌面快捷方式原来有就重建。
  - Linux、Homebrew、Scoop、zip 解压的、源码构建的：只提示怎么更新（`RK_UPDATE` 的 `how`），不自己换。
- **数据**：数据库比程序认识的新（`user_version` > `STORE_VERSION`）时不打开、不写，提示安装新版（`core-db-newer`）；每次要迁移前先 `VACUUM INTO <数据目录>/backup/state-v<旧>.sqlite`，留两份，超过 1 GB 不拷。`usage.db` 是导出的数据，新版本的照旧重建。

## 更新内容（更新后第一次打开）

2026-12-18 加。更新前的对话框照旧只给一段摘要（清单的 `summary`）和网站链接；更新后 app 自己说一次，日志随程序带着，离线也能看，包管理器、zip、源码构建装的也一样。

- **日志编进程序**：CMake 配置时读 `changelog/<版本>.<语言>.md`（文件名就是版本和语言），按版本从新到旧写成字节数组，生成构建目录里的 `whatsnew_data.c`（模板 `src/ui/views/whatsnew_data.c.in`，不进版本管理）。总共最多 `YC_CHANGELOG_BYTES`（512 KB），超出时更旧的不带（网站上都有），配置时打一行 `changelog: … left out`。改了日志文件会重新配置（`CMAKE_CONFIGURE_DEPENDS`）。现在 16 个文件约 40 KB。
- **读日志**：`text/changelog.c`（纯的，单测 `test_changelog`）：开头的 `version`、`date`、`released`，正文，摘要 = 正文第一段（正文以标题或列表开头时没有摘要）。挑哪些版本：不比当前版本新（预览版 `X.Y.Z-pre` 显示 `X.Y.Z` 的那份，发版前就写好、`released: false`），每个版本一份（界面语言的，没有就英文），从新到旧最多 `YB_CHANGELOG_SHOW`（12）个。日志文件是仓库自己的，不算外部输入，没有 fuzz；解析照样只按长度读、没有开头的版本信息就不算。
- **记住上次的版本**：设置 `ui.seenVersion`（本机的设置，`ui.` 开头的键都是；`settings.c` 的 `ui_pref_seen_version`）。启动后设置到了再等 3 秒（窗口稳定、项目列表到了）看一次：比上次的新就提示，并记下当前版本；相同不做事；降级、第一次运行（没有记录、也没有项目）只记下不提示。没有记录但已经有项目的，当成从加这个设置之前的版本升上来，也提示（只把当前版本标成“新”）。自测、基准（`YCODE_BENCH`）、录制（`YCODE_RECORD`）不看也不记，`WHATSNEW` 场景自己设上次的版本。
- **提示**：一条 toast（`kit_toast_action`）：“已更新到 YCode X.Y.Z”，下面是摘要的第一句（最多 110 字节，按字符截断加“…”），按钮“看看新内容”，停 20 秒（鼠标放上去时不走）。不弹对话框，不打断手上的事。
- **面板**：`ui/views/whatsnew.c`，窗口级的 `kit_modal`（640×600，窗口小时收进窗口）。版本号、日期，比上次运行的版本新的标“新”，没发布的标“预览”；正文用 `cui_markdown`（`compact`，标题比版本号小），整个放在滚动区里；“网站上的全部版本”固定在滚动区下面。打开面板时 toast 收掉。入口：toast 的按钮、命令面板的“YCode 的更新内容”（不进菜单栏，没有“帮助”菜单）、设置“关于”页版本号下面的链接（先关掉设置）。
- **写日志的人要知道的**：第一段是摘要，toast 里只显示它的第一句，所以第一句要能单独看懂；正文里的二级标题分组（`## 会话`），列表写条目。

## 测试

- 单测：`test_changelog`（日志的解析、挑版本、什么时候算更新，仓库里的日志文件都读得出）、`test_version`（SemVer 的顺序）、`test_update`（minisign 2.0.1 签的真清单，别的钥匙、改一个字节、改可信注释都拒绝；解析的各种拒绝）、`test_store`（迁移前的备份、新数据库不打开）。
- fuzz：`fuzz_update`（清单、签名、钥匙、版本比较）。
- 端到端：`tools/test-update.sh`（macOS）：`YCODE_PACKAGE_SELFTEST=1 tools/package-macos.sh` 打的带自测的 app（`build-release-test/dist/`；给人用的包里没有自测，脚本遇到会直说）复制一份、做一个标成 9.9.9 的新 app、临时钥匙签清单、本机 HTTPS 服务器（自签证书：`YCODE_HTTP=curl` 加 `YCODE_HTTP_CACERT`，2026-12-11 起请求走 core/net，系统的实现不能加证书）；自测 `YCODE_SELFTEST_UPDATE` 等对话框、下载、就绪后退出；检查磁盘上的 app 换成了 9.9.9 且签名完好。2026-12-10 实测一次通过，截图 `update-available`、`update-ready`。不在全量里（2026-12-16 起），发版时照 `docs/release-runbook.md` 手动跑。
- 测试用的环境变量：`YCODE_UPDATE_URL`（清单地址）、`YCODE_UPDATE_PUBKEY`（钥匙）、`YCODE_HTTP_CACERT`（证书，只有 curl 那种认；配 `YCODE_HTTP=curl`）、`YCODE_UPDATE_FIRST_MS`（第一次检查的延迟）、`YCODE_UPDATE_SELF`（任何构建都当成能自己更新）、`YCODE_UPDATE_NO_APPLY`（退出时不装）、`YCODE_NO_DB_BACKUP`。
